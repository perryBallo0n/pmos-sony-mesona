#!/usr/bin/env python3
"""Power button sleep/wake + idle auto-sleep + battery LED + volume keys +
headphone jack routing + capacitive bottom virtual keys daemon
for Sony Xperia Miro (MSM7225A, Linux 3.4).

Config: /etc/miro-powerd.conf
Signals:
  - SIGUSR1: force sleep
  - SIGUSR2: force wake
  - SIGTERM / SIGINT: wake safely and exit
"""
import fcntl
import glob
import os
import re
import select
import signal
import struct
import subprocess
import time

PID_FILE = "/tmp/miro-powerd.pid"
LOCK_PID_FILE = "/tmp/miro-lock.pid"
LOCK_STATE_FILE = "/tmp/miro-lock.state"
CONF_FILE = "/etc/miro-powerd.conf"

BL_PATH = "/sys/class/backlight/msmfb_bl0/brightness"
LED_PATH = "/sys/class/led/fih_led/control"
JACK_PATH = "/sys/class/switch/h2w/state"
BAT_CAP_PATH = "/sys/class/power_supply/battery/capacity"
BAT_STATUS_PATH = "/sys/class/power_supply/battery/status"
USB_ONLINE_PATH = "/sys/class/power_supply/usb/online"
AC_ONLINE_PATH = "/sys/class/power_supply/ac/online"

EV_SYN = 0
SYN_REPORT = 0
EV_KEY = 1
EV_ABS = 3

KEY_VOLUMEDOWN = 114
KEY_VOLUMEUP = 115
KEY_POWER = 116

ABS_MT_POSITION_X = 0x35
ABS_MT_POSITION_Y = 0x36
ABS_MT_PRESSURE = 0x3A

BEZEL_Y_THRESHOLD = 1030
EVIOCGRAB = 0x40044590
EVENT_SIZE = 16  # Linux 3.4 32-bit struct input_event: IIHHi

DEV_SPEAKER = 6
DEV_HEADSET = 3
VOL_MIN = -50
VOL_MAX = 16
VOL_STEP = 4

X11_ENV = {
    "DISPLAY": ":0",
    "HOME": "/home/user",
    "USER": "user",
    "LOGNAME": "user",
    "XDG_CONFIG_HOME": "/home/user/.config",
    "XDG_RUNTIME_DIR": "/tmp/runtime-user",
    "PATH": "/usr/local/bin:/usr/bin:/bin",
}


def log(msg):
    print(f"[miro-powerd] {msg}", flush=True)


def load_config():
    cfg = {
        "IDLE_TIMEOUT": 120,
        "IDLE_TIMEOUT_USB": 300,
        "DIM_BEFORE_SLEEP": 15,
        "DIM_BRIGHTNESS": 18,
        "LED_BATTERY": 1,
        "VKEYS_ENABLED": 1,
    }
    try:
        with open(CONF_FILE, "r") as f:
            for line in f:
                line = line.split("#", 1)[0].strip()
                if "=" not in line:
                    continue
                k, v = line.split("=", 1)
                k = k.strip().upper()
                v = v.strip()
                if k in cfg:
                    try:
                        cfg[k] = int(v)
                    except ValueError:
                        pass
    except OSError:
        pass
    return cfg


def find_input_device(preferred_name, fallback_path):
    for ev_dir in sorted(glob.glob("/sys/class/input/event*")):
        name_file = os.path.join(ev_dir, "device", "name")
        try:
            with open(name_file, "r", errors="replace") as f:
                name = f.read().strip()
            if preferred_name in name:
                dev = "/dev/input/" + os.path.basename(ev_dir)
                if os.path.exists(dev):
                    return dev, name
        except OSError:
            pass
    if preferred_name == "7k_handset":
        for ev_dir in sorted(glob.glob("/sys/class/input/event*")):
            cap_file = os.path.join(ev_dir, "device", "capabilities", "key")
            try:
                with open(cap_file, "r") as f:
                    words = [int(x, 16) for x in f.read().strip().split()]
                if len(words) >= 4 and (words[-4] & (1 << (KEY_POWER % 32))):
                    dev = "/dev/input/" + os.path.basename(ev_dir)
                    if os.path.exists(dev):
                        return dev, "keycap-116"
            except (OSError, ValueError):
                pass
    return fallback_path, "fallback"


def read_sysfs_str(path, default=""):
    try:
        with open(path, "r") as f:
            return f.read().strip()
    except OSError:
        return default


def write_sysfs(path, value):
    try:
        with open(path, "w") as f:
            f.write(value)
        return True
    except OSError as e:
        log(f"write {path} failed: {e}")
        return False


def read_brightness(default=127):
    val_s = read_sysfs_str(BL_PATH, "")
    try:
        val = int(val_s)
        if val > 0:
            return val
    except ValueError:
        pass
    return default


def read_jack_state():
    return read_sysfs_str(JACK_PATH, "0") != "0"


def is_external_power():
    return read_sysfs_str(USB_ONLINE_PATH, "0") == "1" or read_sysfs_str(AC_ONLINE_PATH, "0") == "1"


def is_screen_locked():
    return read_sysfs_str(LOCK_STATE_FILE, "unlocked") == "locked"


def is_presentation_mode():
    try:
        out = subprocess.check_output(
            ["xfconf-query", "-c", "xfce4-power-manager", "-p", "/xfce4-power-manager/presentation-mode"],
            text=True, stderr=subprocess.DEVNULL, timeout=2,
            env=X11_ENV, user=10000, group=10000,
        )
        return out.strip().lower() == "true"
    except (OSError, subprocess.SubprocessError, TypeError):
        return False


def get_pcm_vol(default=8):
    try:
        out = subprocess.check_output(
            ["amixer", "-c", "0", "cget", "name=PCM Playback Volume"],
            text=True, stderr=subprocess.DEVNULL, timeout=3,
        )
        m = re.search(r":\s*values=(-?\d+)", out)
        if m:
            return int(m.group(1))
    except (OSError, subprocess.SubprocessError, ValueError):
        pass
    return default


def set_pcm_vol(val):
    val = max(VOL_MIN, min(VOL_MAX, int(val)))
    try:
        subprocess.run(
            ["amixer", "-c", "0", "cset", "name=PCM Playback Volume", str(val)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
        )
        log(f"vol={val} dB")
    except (OSError, subprocess.SubprocessError):
        pass
    return val


def set_audio_route(headset):
    dev = DEV_HEADSET if headset else DEV_SPEAKER
    try:
        subprocess.run(
            ["amixer", "-c", "0", "cset", "name=device", f"{dev},0,1"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
        )
        subprocess.run(
            ["amixer", "-c", "0", "cset", "name=Device Volume", f"{dev},6"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
        )
        log(f"audio route -> {'headset' if headset else 'speaker'} (dev={dev})")
    except (OSError, subprocess.SubprocessError) as e:
        log(f"audio route failed: {e}")


def signal_lock(sig):
    try:
        with open(LOCK_PID_FILE, "r") as f:
            pid = int(f.read().strip())
        os.kill(pid, sig)
        return True
    except (OSError, ValueError):
        return False


def signal_refresher(sig):
    try:
        out = subprocess.check_output(["pidof", "msm-fb-refresher"], text=True, stderr=subprocess.DEVNULL)
        for tok in out.strip().split():
            try:
                os.kill(int(tok), sig)
            except (OSError, ValueError):
                pass
    except (OSError, subprocess.CalledProcessError):
        pass


def compute_led_state():
    cap_s = read_sysfs_str(BAT_CAP_PATH, "100")
    status = read_sysfs_str(BAT_STATUS_PATH, "Unknown")
    try:
        cap = int(cap_s)
    except ValueError:
        cap = 100
    if status in ("Charging", "Full"):
        if status == "Full" or cap >= 90:
            return "chg_full", ["01 2 0\n", "01 0 0\n", "01 1 1\n"]
        if cap < 15:
            return "chg_low", ["01 2 0\n", "01 1 0\n", "01 0 1\n"]
        return "chg_mid", ["01 2 0\n", "01 0 1\n", "01 1 1\n"]
    if cap <= 15:
        return "dis_low", ["01 2 0\n", "01 1 0\n", "02 0 1\n"]
    return "off", ["01 0 0\n", "01 1 0\n", "01 2 0\n"]


def run_user_cmd(argv):
    try:
        subprocess.Popen(
            argv,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            env=X11_ENV,
            user=10000,
            group=10000,
            start_new_session=True,
        )
    except (OSError, TypeError) as e:
        log(f"vkey cmd {argv} failed: {e}")


def fire_vkey(name, dur, x, y):
    log(f"vkey {name} dur={dur:.2f}s x={x} y={y}")
    is_long = (dur >= 0.6)
    if name == "BACK":
        if is_long:
            run_user_cmd(["xdotool", "key", "--clearmodifiers", "Escape"])
        else:
            run_user_cmd(["xdotool", "key", "--clearmodifiers", "alt+Left"])
    elif name == "HOME":
        if is_long:
            run_user_cmd(["xdotool", "key", "--clearmodifiers", "ctrl+alt+d"])
        else:
            run_user_cmd(["xfce4-popup-whiskermenu"])
    elif name == "MENU":
        if is_long:
            run_user_cmd(["xdotool", "key", "--clearmodifiers", "Menu"])
        else:
            run_user_cmd(["/usr/local/bin/miro-kbd-toggle"])


def main():
    with open(PID_FILE, "w") as f:
        f.write(f"{os.getpid()}\n")

    cfg = load_config()
    pwr_dev, pwr_name = find_input_device("7k_handset", "/dev/input/event7")
    touch_dev, touch_name = find_input_device("cyttsp_i2c_tma340", "/dev/input/event3")
    vol_dev, vol_name = find_input_device("fih_gpio-keys", "/dev/input/event2")

    log(
        f"started pid={os.getpid()} power={pwr_dev} ({pwr_name}) "
        f"touch={touch_dev} ({touch_name}) vol={vol_dev} ({vol_name}) cfg={cfg}"
    )

    last_jack = read_jack_state()
    set_audio_route(last_jack)
    cur_vol = get_pcm_vol(8)

    sig_r, sig_w = os.pipe()
    for fd in (sig_r, sig_w):
        fl = fcntl.fcntl(fd, fcntl.F_GETFL)
        fcntl.fcntl(fd, fcntl.F_SETFL, fl | os.O_NONBLOCK)

    def push_sig(byte):
        def handler(_signum, _frame):
            try:
                os.write(sig_w, byte)
            except OSError:
                pass
        return handler

    signal.signal(signal.SIGUSR1, push_sig(b"S"))
    signal.signal(signal.SIGUSR2, push_sig(b"W"))
    signal.signal(signal.SIGTERM, push_sig(b"Q"))
    signal.signal(signal.SIGINT, push_sig(b"Q"))

    pwr_fd = os.open(pwr_dev, os.O_RDONLY | os.O_NONBLOCK)
    vol_fd = None
    try:
        vol_fd = os.open(vol_dev, os.O_RDONLY | os.O_NONBLOCK)
    except OSError as e:
        log(f"vol_fd open failed: {e}")

    touch_fd = None
    try:
        touch_fd = os.open(touch_dev, os.O_RDONLY | os.O_NONBLOCK)
    except OSError as e:
        log(f"touch_fd open failed: {e}")

    sleeping = False
    dimmed = False
    saved_bl = read_brightness(127)
    pre_dim_bl = saved_bl
    press_ts = None
    last_toggle = 0.0
    last_activity = time.monotonic()
    last_jack_check = time.monotonic()
    last_led_check = 0.0
    last_led_state = None
    last_idle_check = time.monotonic()

    # Touch MT state for virtual capacitive buttons
    cur_x = None
    cur_y = None
    cur_p = None
    vkey_active = None
    vkey_start = 0.0
    vkey_last_x = 0
    vkey_last_y = 0
    vkey_last_fire = 0.0

    def update_battery_led(force=False):
        nonlocal last_led_state
        if not cfg["LED_BATTERY"]:
            return
        state, cmds = compute_led_state()
        if force or state != last_led_state:
            for c in cmds:
                write_sysfs(LED_PATH, c)
            last_led_state = state
            log(f"led battery state -> {state}")

    def restore_from_dim():
        nonlocal dimmed
        if dimmed:
            bl = pre_dim_bl if pre_dim_bl >= 10 else 127
            write_sysfs(BL_PATH, f"{bl}\n")
            dimmed = False

    def mark_activity():
        nonlocal last_activity
        last_activity = time.monotonic()
        if not sleeping and dimmed:
            restore_from_dim()

    def go_sleep():
        nonlocal sleeping, dimmed, saved_bl, last_toggle, vkey_active
        if sleeping:
            return
        if dimmed:
            saved_bl = pre_dim_bl if pre_dim_bl >= 10 else 127
            dimmed = False
        else:
            cur = read_brightness(0)
            if cur > 0:
                saved_bl = cur
        vkey_active = None
        signal_lock(signal.SIGHUP)
        time.sleep(0.05)
        write_sysfs(BL_PATH, "0\n")
        signal_refresher(signal.SIGSTOP)
        if touch_fd is not None:
            try:
                fcntl.ioctl(touch_fd, EVIOCGRAB, 1)
            except OSError as e:
                log(f"touch grab failed: {e}")
        write_sysfs(LED_PATH, "01 5 0\n")
        update_battery_led(force=True)
        sleeping = True
        last_toggle = time.monotonic()
        log(f"sleep (saved_bl={saved_bl})")

    def wake_up():
        nonlocal sleeping, dimmed, last_toggle, last_activity, vkey_active
        vkey_active = None
        if touch_fd is not None:
            try:
                fcntl.ioctl(touch_fd, EVIOCGRAB, 0)
            except OSError:
                pass
        signal_refresher(signal.SIGCONT)
        signal_lock(signal.SIGUSR2)
        bl = saved_bl if saved_bl >= 10 else 127
        write_sysfs(BL_PATH, f"{bl}\n")
        write_sysfs(LED_PATH, "01 5 1\n")
        update_battery_led(force=True)
        sleeping = False
        dimmed = False
        now = time.monotonic()
        last_toggle = now
        last_activity = now
        log(f"wake (bl={bl})")

    def classify_vkey(x):
        if x < 341:
            return "BACK"
        if x < 683:
            return "HOME"
        return "MENU"

    update_battery_led(force=True)

    try:
        running = True
        while running:
            rfds = [sig_r, pwr_fd]
            if vol_fd is not None:
                rfds.append(vol_fd)
            if touch_fd is not None:
                rfds.append(touch_fd)
            try:
                readable, _, _ = select.select(rfds, [], [], 1.0)
            except InterruptedError:
                continue

            if sig_r in readable:
                try:
                    data = os.read(sig_r, 64)
                except OSError:
                    data = b""
                for b in data:
                    if b == ord("S"):
                        go_sleep()
                    elif b == ord("W"):
                        wake_up()
                    elif b == ord("Q"):
                        running = False
                        break

            if pwr_fd in readable:
                try:
                    buf = os.read(pwr_fd, EVENT_SIZE * 16)
                except OSError:
                    buf = b""
                for off in range(0, len(buf) - (len(buf) % EVENT_SIZE), EVENT_SIZE):
                    _sec, _usec, ev_type, ev_code, ev_val = struct.unpack_from("<IIHHi", buf, off)
                    if ev_type == EV_KEY and ev_code == KEY_POWER:
                        now = time.monotonic()
                        if ev_val == 1:
                            press_ts = now
                        elif ev_val == 0 and press_ts is not None:
                            dur = now - press_ts
                            press_ts = None
                            if dur < 2.5 and (now - last_toggle) >= 0.35:
                                if sleeping:
                                    wake_up()
                                else:
                                    go_sleep()

            if vol_fd is not None and vol_fd in readable:
                try:
                    buf = os.read(vol_fd, EVENT_SIZE * 16)
                except OSError:
                    buf = b""
                for off in range(0, len(buf) - (len(buf) % EVENT_SIZE), EVENT_SIZE):
                    _sec, _usec, ev_type, ev_code, ev_val = struct.unpack_from("<IIHHi", buf, off)
                    if ev_type == EV_KEY and ev_val in (1, 2):
                        mark_activity()
                        if ev_code == KEY_VOLUMEUP:
                            cur_vol = set_pcm_vol(cur_vol + VOL_STEP)
                        elif ev_code == KEY_VOLUMEDOWN:
                            cur_vol = set_pcm_vol(cur_vol - VOL_STEP)

            if touch_fd is not None and touch_fd in readable:
                try:
                    buf = os.read(touch_fd, EVENT_SIZE * 64)
                except OSError:
                    buf = b""
                if not sleeping and buf:
                    mark_activity()
                    for off in range(0, len(buf) - (len(buf) % EVENT_SIZE), EVENT_SIZE):
                        _sec, _usec, ev_type, ev_code, ev_val = struct.unpack_from("<IIHHi", buf, off)
                        if ev_type == EV_ABS:
                            if ev_code == ABS_MT_POSITION_X:
                                cur_x = ev_val
                            elif ev_code == ABS_MT_POSITION_Y:
                                cur_y = ev_val
                            elif ev_code == ABS_MT_PRESSURE:
                                cur_p = ev_val
                        elif ev_type == EV_SYN and ev_code == SYN_REPORT:
                            now = time.monotonic()
                            active = (cur_y is not None) and (cur_p is None or cur_p > 0)
                            if active:
                                if cur_y > BEZEL_Y_THRESHOLD and cur_x is not None:
                                    if vkey_active is None:
                                        vkey_active = classify_vkey(cur_x)
                                        vkey_start = now
                                    vkey_last_x = cur_x
                                    vkey_last_y = cur_y
                            else:
                                if vkey_active is not None:
                                    name = vkey_active
                                    dur = now - vkey_start
                                    vkey_active = None
                                    if (
                                        cfg["VKEYS_ENABLED"]
                                        and not is_screen_locked()
                                        and (now - vkey_last_fire) >= 0.28
                                    ):
                                        vkey_last_fire = now
                                        fire_vkey(name, dur, vkey_last_x, vkey_last_y)
                            cur_x = None
                            cur_y = None
                            cur_p = None

            now = time.monotonic()
            if (now - last_jack_check) >= 1.5:
                last_jack_check = now
                jack = read_jack_state()
                if jack != last_jack:
                    last_jack = jack
                    set_audio_route(jack)

            if (now - last_led_check) >= 15.0:
                last_led_check = now
                update_battery_led(force=False)

            if not sleeping and (now - last_idle_check) >= 1.0:
                last_idle_check = now
                timeout = cfg["IDLE_TIMEOUT_USB"] if is_external_power() else cfg["IDLE_TIMEOUT"]
                if timeout > 0:
                    idle = now - last_activity
                    dim_at = max(0, timeout - cfg["DIM_BEFORE_SLEEP"])
                    if idle >= timeout:
                        if not is_presentation_mode():
                            go_sleep()
                        else:
                            last_activity = now
                    elif idle >= dim_at and not dimmed:
                        if not is_presentation_mode():
                            pre_dim_bl = read_brightness(127)
                            dim_bl = min(pre_dim_bl, cfg["DIM_BRIGHTNESS"])
                            write_sysfs(BL_PATH, f"{dim_bl}\n")
                            dimmed = True
                        else:
                            last_activity = now
    finally:
        if touch_fd is not None:
            try:
                fcntl.ioctl(touch_fd, EVIOCGRAB, 0)
            except OSError:
                pass
        if sleeping:
            wake_up()
        for fd in (pwr_fd, vol_fd, touch_fd, sig_r, sig_w):
            if fd is not None:
                try:
                    os.close(fd)
                except OSError:
                    pass
        try:
            if os.path.exists(PID_FILE):
                with open(PID_FILE, "r") as f:
                    if f.read().strip() == str(os.getpid()):
                        os.remove(PID_FILE)
        except OSError:
            pass
        log("exited cleanly")


if __name__ == "__main__":
    main()
