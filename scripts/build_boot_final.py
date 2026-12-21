import hashlib
import shutil
import struct
import subprocess
from pathlib import Path

def run(cmd):
    print('>', cmd)
    r = subprocess.run(cmd, shell=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f'Failed ({r.returncode}): {cmd}')

rd = Path('/tmp/rd_final')
if rd.exists():
    shutil.rmtree(rd)
for d in ['bin', 'sbin', 'dev', 'dev/pts', 'dev/shm', 'dev/input', 'dev/block', 'proc', 'sys', 'tmp', 'sysroot', 'etc', 'usr/bin', 'lib']:
    (rd / d).mkdir(parents=True, exist_ok=True)

shutil.copy2('/root/cm12.1/out/target/product/mesona/root/logo.rle', rd / 'logo.rle')
bb_dst = rd / 'sbin/busybox'
shutil.copy2('/root/cm12.1/out/target/product/mesona/utilities/busybox', bb_dst)
bb_dst.chmod(0o755)
(rd / 'bin/sh').symlink_to('/sbin/busybox')
(rd / 'sbin/sh').symlink_to('/sbin/busybox')

unudhcpd_src = Path('/tmp/rd_v2/usr/bin/unudhcpd')
ld_src = Path('/tmp/rd_v2/usr/lib/ld-musl-armhf.so.1')
if unudhcpd_src.exists() and ld_src.exists():
    shutil.copy2(unudhcpd_src, rd / 'usr/bin/unudhcpd')
    (rd / 'usr/bin/unudhcpd').chmod(0o755)
    shutil.copy2(ld_src, rd / 'lib/ld-musl-armhf.so.1')
    (rd / 'lib/ld-musl-armhf.so.1').chmod(0o755)
    (rd / 'lib/libc.musl-armv7.so.1').symlink_to('ld-musl-armhf.so.1')

init_script = """#!/sbin/busybox sh
export PATH=/sbin:/bin:/usr/bin
/sbin/busybox --install -s /sbin
mkdir -p /proc /sys /dev /dev/pts /dev/shm /dev/input /dev/block /tmp /sysroot
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t tmpfs -o mode=755 tmpfs /dev
mkdir -p /dev/pts /dev/shm /dev/input /dev/block
mount -t devpts devpts /dev/pts

[ -c /dev/null ] || mknod -m 666 /dev/null c 1 3
[ -c /dev/zero ] || mknod -m 666 /dev/zero c 1 5
[ -c /dev/random ] || mknod -m 666 /dev/random c 1 8
[ -c /dev/urandom ] || mknod -m 666 /dev/urandom c 1 9
[ -c /dev/kmsg ] || mknod -m 644 /dev/kmsg c 1 11
[ -c /dev/console ] || mknod -m 600 /dev/console c 5 1
[ -c /dev/tty ] || mknod -m 666 /dev/tty c 5 0
[ -c /dev/ptmx ] || mknod -m 666 /dev/ptmx c 5 2
[ -c /dev/fb0 ] || mknod -m 666 /dev/fb0 c 29 0
for i in 0 1 2 3 4 5 6 7; do
  [ -c /dev/input/event$i ] || mknod -m 666 /dev/input/event$i c 13 $((64+i))
done
[ -b /dev/mmcblk0 ] || mknod -m 600 /dev/mmcblk0 b 179 0
[ -b /dev/mmcblk0p3 ] || mknod -m 600 /dev/mmcblk0p3 b 179 3
[ -b /dev/mmcblk0p10 ] || mknod -m 600 /dev/mmcblk0p10 b 179 10
[ -b /dev/mmcblk0p11 ] || mknod -m 600 /dev/mmcblk0p11 b 179 11
[ -b /dev/mmcblk0p15 ] || mknod -m 600 /dev/mmcblk0p15 b 179 15
[ -b /dev/mmcblk0p16 ] || mknod -m 600 /dev/mmcblk0p16 b 179 16

# GREEN LED + 100ms vibrate = kernel + /init started
echo "01 5 1" > /sys/class/led/fih_led/control 2>/dev/null || true
echo 100 > /sys/class/timed_output/vibrator/enable 2>/dev/null || true

# Official Sony Xperia Miro RNDIS config (0fce:7146, bDeviceClass 224)
if [ -d /sys/class/android_usb/android0 ]; then
  echo 0 > /sys/class/android_usb/android0/enable 2>/dev/null || true
  echo Sony > /sys/class/android_usb/android0/f_rndis/manufacturer 2>/dev/null || true
  echo 0fce > /sys/class/android_usb/android0/f_rndis/vendorID 2>/dev/null || true
  echo 1 > /sys/class/android_usb/android0/f_rndis/wceis 2>/dev/null || true
  echo 0fce > /sys/class/android_usb/android0/idVendor 2>/dev/null || true
  echo 7146 > /sys/class/android_usb/android0/idProduct 2>/dev/null || true
  echo rndis > /sys/class/android_usb/android0/functions 2>/dev/null || true
  echo 224 > /sys/class/android_usb/android0/bDeviceClass 2>/dev/null || true
  echo 1 > /sys/class/android_usb/android0/enable 2>/dev/null || true
fi
ifconfig rndis0 172.16.42.1 netmask 255.255.255.0 up 2>/dev/null || true

# Wait up to 6s for /dev/mmcblk0p15 and switch_root into OpenRC postmarketOS!
i=0
while [ $i -lt 6 ]; do
  [ -b /dev/mmcblk0p15 ] && break
  sleep 1
  i=$((i+1))
done

if mount -t ext4 -o rw /dev/mmcblk0p15 /sysroot 2>/tmp/mount.err && [ -L /sysroot/sbin/init -o -e /sysroot/sbin/init ]; then
  mount --move /dev /sysroot/dev
  mount --move /proc /sysroot/proc
  mount --move /sys /sysroot/sys
  exec switch_root /sysroot /sbin/init
fi

# Fallback if rootfs mount failed -> RED LED + telnet debug shell on 172.16.42.1:23
echo "01 5 0" > /sys/class/led/fih_led/control 2>/dev/null || true
echo "01 4 1" > /sys/class/led/fih_led/control 2>/dev/null || true
sleep 1
ifconfig rndis0 172.16.42.1 netmask 255.255.255.0 up 2>/dev/null || true
telnetd -b 172.16.42.1 -p 23 -l /sbin/sh
while true; do sleep 10; done
"""
init_p = rd / 'sbin/init.sh'
init_p.write_text(init_script)
init_p.chmod(0o755)
assert b'\r' not in init_p.read_bytes(), 'CRLF found!'
(rd / 'init').symlink_to('sbin/init.sh')

initramfs = Path('/root/pmos/out/initramfs_final.gz')
run(f'/root/cm12.1/out/host/linux-x86/bin/mkbootfs {rd} | gzip > {initramfs}')
data = initramfs.read_bytes()
pad = (4 - (len(data) % 4)) % 4
if pad:
    initramfs.write_bytes(data + b'\x00' * pad)

kernel = Path('/root/cm12.1/out/target/product/mesona/kernel')
cmdline = Path('/root/cm12.1/device/sony/mesona/config/cmdline.txt')
boot_out = Path('/root/pmos/out/boot-pmos-final.img')
run(f'python2.7 /root/cm12.1/device/sony/tamsui-common/tools/mkelf.py -o {boot_out} {kernel}@0x00208000 {initramfs}@0x01400000,ramdisk {cmdline}@cmdline')

raw = boot_out.read_bytes()
for j in range(3):
    ptype, poff, pvaddr, ppaddr, pfilesz, pmemsz, pflags, palign = struct.unpack('<8I', raw[52+j*32:52+(j+1)*32])
    assert poff % 4 == 0 and pfilesz % 4 == 0 and pmemsz % 4 == 0
    print(f'phdr[{j}]: off={hex(poff)} filesz={hex(pfilesz)}')

sha = hashlib.sha256(raw).hexdigest()
win_out = Path('/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch/boot-pmos-final.img')
shutil.copy2(boot_out, win_out)
print(f'SHA256: {sha}')
print(f'COPIED {boot_out} ({len(raw)} bytes, {len(raw)/(1024*1024):.2f} MiB) -> {win_out}')
