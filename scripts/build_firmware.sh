#!/bin/sh
set -e

OUTDIR=/mnt/d/xperia-miro-pmos-xfce
RAW_TAR="$OUTDIR/_tmp_raw.tar"
BOOT_IMG="/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch/boot-pmos-final.img"
IMG2SIMG="/root/cm12.1/out/host/linux-x86/bin/img2simg"
WORK=/tmp/pmos_release
ROOTFS="$WORK/rootfs"
FBKIT="$WORK/fastboot_kit"
RCKIT="$WORK/recovery_kit"

echo "=== 1. Test raw tarball ==="
tar -tf "$RAW_TAR" >/dev/null
ls -lh "$RAW_TAR"

echo "=== 2. Extract & sanitize rootfs ==="
rm -rf "$WORK"
mkdir -p "$ROOTFS" "$FBKIT" "$RCKIT"
tar --numeric-owner -xpf "$RAW_TAR" -C "$ROOTFS"
rm -f "$RAW_TAR"

# Remove personal credentials, device host keys, caches, logs, backups
rm -f "$ROOTFS"/etc/NetworkManager/system-connections/*
rm -f "$ROOTFS"/home/user/.ssh/authorized_keys
rm -f "$ROOTFS"/etc/ssh/ssh_host_*
rm -rf "$ROOTFS"/tmp/* "$ROOTFS"/tmp/.[!.]* 2>/dev/null || true
rm -rf "$ROOTFS"/var/log/* "$ROOTFS"/var/cache/apk/*
rm -rf "$ROOTFS"/home/user/.local/share/keyrings/*
rm -f "$ROOTFS"/home/user/.ash_history "$ROOTFS"/home/user/.bash_history "$ROOTFS"/root/.ash_history
rm -f "$ROOTFS"/etc/inittab.bak "$ROOTFS"/etc/local.d/10-sony-rndis.start.bak
rm -f "$ROOTFS"/etc/local.d/20-openbox-gui.start.orig
rm -f "$ROOTFS"/etc/pulse/daemon.conf.orig "$ROOTFS"/etc/pulse/client.conf.orig
rm -f "$ROOTFS"/usr/local/lib/libmiro_fb_fix.so.v2bak
rm -rf "$ROOTFS"/home/user/Storage/* "$ROOTFS"/home/user/Storage/.[!.]* 2>/dev/null || true
rm -rf "$ROOTFS"/home/user/.cache/* "$ROOTFS"/home/user/.config/netsurf/* 2>/dev/null || true
if [ -f "$ROOTFS/home/user/.config/xfce4/xfconf/xfce-perchannel-xml/xfce4-panel.xml" ]; then
  sed -i '/[Ww]ang[Xx]ian/d' "$ROOTFS/home/user/.config/xfce4/xfconf/xfce-perchannel-xml/xfce4-panel.xml"
fi

mkdir -p "$ROOTFS/proc" "$ROOTFS/sys" "$ROOTFS/dev" "$ROOTFS/run" "$ROOTFS/tmp" "$ROOTFS/var/log" "$ROOTFS/var/cache/apk" "$ROOTFS/home/user/Storage"
chown 10000:10000 "$ROOTFS/home/user/Storage"
chmod 1777 "$ROOTFS/tmp"

echo "=== 3. Verify sanitized rootfs ==="
ls -la "$ROOTFS/usr/local/bin/miro-checkpw"
CHECKPW_MODE=$(stat -c '%a' "$ROOTFS/usr/local/bin/miro-checkpw")
echo "miro-checkpw mode: $CHECKPW_MODE"
test "$CHECKPW_MODE" = "4755"

for f in \
  usr/local/bin/miro-fbcon \
  usr/local/bin/miro-fbcon-start \
  usr/local/bin/miro-kbd.py \
  usr/local/bin/miro-lock.py \
  usr/local/bin/miro-powerd.py \
  usr/local/bin/xflock4 \
  usr/local/lib/libmiro_fb_fix.so \
  usr/local/lib/libmiro_compat.so \
  usr/local/lib/libmiro_nm_fix.so \
  etc/local.d/15-miro-audio.start \
  etc/asound.conf \
  etc/pulse/default.pa.d/99-miro-alsa.pa \
  home/user/.config/autostart/pipewire.desktop \
  usr/local/bin/miro-usb-mode \
  usr/local/bin/miro-usb-gui.py \
  etc/doas.d/20-miro-usb.conf \
  usr/share/applications/miro-usb-mode.desktop \
  "home/user/Desktop/USB Mode.desktop" \
  home/user/.config/gtk-3.0/gtk.css \
  usr/local/bin/miro-winfit.py \
  etc/xdg/autostart/miro-winfit.desktop \
  etc/local.d/05-miro-zram.start \
  etc/miro-powerd.conf \
  home/user/.config/xfce4/xfconf/xfce-perchannel-xml/xfce4-power-manager.xml \
  usr/bin/netsurf \
  usr/bin/zathura \
  usr/bin/mpg123 \
  usr/bin/xdotool; do
  test -e "$ROOTFS/$f" || { echo "MISSING: $f"; exit 1; }
done
echo "ALL_CUSTOM_FILES_OK"

if grep -q telnetd "$ROOTFS/etc/inittab"; then
  echo "ERROR: telnetd still in inittab!"
  exit 1
fi
echo "INITTAB_CLEAN_OK"

STORAGE_CNT=$(ls -1A "$ROOTFS/home/user/Storage" | wc -l)
echo "Storage entries count: $STORAGE_CNT"
test "$STORAGE_CNT" -eq 0

NM_CNT=$(ls -1A "$ROOTFS/etc/NetworkManager/system-connections" | wc -l)
echo "NM connections count: $NM_CNT"
test "$NM_CNT" -eq 0

SSH_CNT=$(ls -1 "$ROOTFS/etc/ssh"/ssh_host_* 2>/dev/null | wc -l)
echo "SSH host keys count: $SSH_CNT"
test "$SSH_CNT" -eq 0

echo "=== 4. Build Linux 3.4 ext4 image & sparse userdata.img ==="
# mmcblk0p15 = 1568768 sectors = 196096 4K blocks
mke2fs -t ext4 -b 4096 -L pmOS_root -O ^metadata_csum,^64bit -d "$ROOTFS" "$WORK/userdata_raw.img" 196096
e2fsck -fn "$WORK/userdata_raw.img"
echo "--- tune2fs features ---"
tune2fs -l "$WORK/userdata_raw.img" | grep -E 'Filesystem features|Filesystem volume name|Block count|Block size'
! tune2fs -l "$WORK/userdata_raw.img" | grep 'Filesystem features' | grep -qE 'metadata_csum|64bit'
echo "EXT4_COMPAT_34_OK"

"$IMG2SIMG" "$WORK/userdata_raw.img" "$FBKIT/userdata.img" 4096
file "$FBKIT/userdata.img"
rm -f "$WORK/userdata_raw.img"
cp "$BOOT_IMG" "$FBKIT/boot.img"

cat > "$FBKIT/flash.bat" << 'EOF'
@echo off
chcp 65001 >nul
echo === Sony Xperia Miro (ST23i) - postmarketOS v25.06 + XFCE 4.20 (v3) ===
echo.
echo Perevedite telefon v rezhim FASTBOOT (vykl -> zazhat Vol+ -> podklyuchit USB).
echo Vnimanie: razdely /boot (mmcblk0p3) i /userdata (mmcblk0p15) budut perezapisany!
echo Razdel Android /system (mmcblk0p10) ne zatragivaetsya.
echo.
pause
fastboot flash boot boot.img
if errorlevel 1 (
    echo [OSHIBKA] Ne udalos proshit boot.img!
    pause
    exit /b 1
)
fastboot flash userdata userdata.img
if errorlevel 1 (
    echo [OSHIBKA] Ne udalos proshit userdata.img!
    pause
    exit /b 1
)
echo.
echo Proshivka zavershena! Perezagruzhaem telefon...
fastboot reboot
pause
EOF
sed -i 's/$/\r/' "$FBKIT/flash.bat"

cat > "$FBKIT/flash.sh" << 'EOF'
#!/bin/sh
set -e
echo "=== Sony Xperia Miro (ST23i) - postmarketOS v25.06 + XFCE 4.20 (v3) ==="
echo "Flashing boot.img (mmcblk0p3) and userdata.img (mmcblk0p15)..."
echo "Android /system (mmcblk0p10) is NOT modified."
fastboot flash boot boot.img
fastboot flash userdata userdata.img
fastboot reboot
EOF
chmod 755 "$FBKIT/flash.sh"

cat > "$FBKIT/README.txt" << 'EOF'
Sony Xperia Miro (ST23i / mesona) — postmarketOS v25.06 + XFCE 4.20 (v3)
=======================================================================

Что входит:
- Автономная загрузка postmarketOS v25.06 (Alpine 3.22, OpenRC) с раздела userdata (mmcblk0p15)
- Проверенное ядро 3.4.0-FXP (boot.img -> mmcblk0p3); раздел Android /system (mmcblk0p10) не затрагивается
- Живые логи загрузки (miro-fbcon) и правильная цветопередача дисплея (libmiro_fb_fix.so)
- ZRAM 192 МБ (05-miro-zram.start) + VM-оптимизация (vm.swappiness=80)
- XFCE 4.20 (Whisker Menu, Thunar, Mousepad, xfce4-terminal, Ristretto, диспетчер задач, настройки)
- Лёгкий софт: NetSurf (браузер), Zathura (PDF), mpg123 (аудиоплеер), xdotool
- Рабочий Wi-Fi (bcmdhd BCM4330B1) через NetworkManager (nm-applet)
- Тач-экранная клавиатура (miro-kbd.py)
- Тач-экран входа/блокировки (miro-lock.py) и управление питанием (miro-powerd.py)
- Автосон с предварительным затемнением, ползунок яркости и процент батареи в панели (power-manager-plugin), LED-индикация заряда/батареи
- Нижние сенсорные кнопки: Назад (Alt+Left / удерж. Esc), Домой (Whisker Menu / удерж. рабочий стол), Меню (клавиатура miro-kbd / удерж. Menu)
- Звук (ALSA + PulseAudio, miro_out), аппаратные кнопки громкости и автопереключение наушников 3.5 мм
- Передача файлов по USB: SFTP, автомонтирование 2 ГБ FAT32 в /home/user/Storage и переключатель USB Mode (RNDIS <-> USB Flash Drive)
- Тач-оптимизация под экран 320x480: одиночный тап, компактный GTK3 CSS и автоподгонка окон (miro-winfit.py)
- Постоянные фиксы совместимости с Linux 3.4 (libmiro_compat.so, libmiro_nm_fix.so)
- Временный отладочный порт telnetd (2323) отключён

Учётные данные:
- Пользователь: user
- Пароль / PIN: 147147
- SSH/SFTP по USB (RNDIS): ssh user@172.16.42.1 (хост-ключи SSH генерируются заново при первой загрузке)

Личные данные удалены:
- Сохранённые сети Wi-Fi, пользовательский SSH authorized_keys, ключи хоста SSH, содержимое /home/user/Storage, кэши браузера и логи удалены из образа.

Прошивка через Fastboot:
1. Переведите телефон в режим Fastboot (выключить -> зажать Vol+ -> подключить USB).
2. Windows: запустите flash.bat
   Linux/macOS: запустите ./flash.sh
3. После перезагрузки дождитесь появления экрана входа и введите PIN 147147 + OK.
EOF

echo "=== 5. Pack Fastboot ZIP ==="
rm -f "$OUTDIR/xperia-miro-pmos-xfce-v3-fastboot.zip"
(cd "$FBKIT" && zip -r -6 "$OUTDIR/xperia-miro-pmos-xfce-v3-fastboot.zip" boot.img userdata.img flash.bat flash.sh README.txt)

echo "=== 6. Build TWRP/CWM Recovery ZIP ==="
tar --numeric-owner -cpzf "$RCKIT/rootfs.tar.gz" -C "$ROOTFS" .
cp "$BOOT_IMG" "$RCKIT/boot.img"
mkdir -p "$RCKIT/META-INF/com/google/android"
: > "$RCKIT/META-INF/com/google/android/updater-script"

cat > "$RCKIT/META-INF/com/google/android/update-binary" << 'EOF'
#!/sbin/sh
OUTFD=$2
ZIPFILE=$3

ui_print() {
  echo "ui_print $1" >&"$OUTFD"
  echo "ui_print" >&"$OUTFD"
}

ui_print "=== Sony Xperia Miro (ST23i) ==="
ui_print "postmarketOS v25.06 + XFCE 4.20 (v3)"
ui_print "ZRAM | Auto-sleep | VKeys | NetSurf"
ui_print " "

ui_print "- Unmounting /data (mmcblk0p15)..."
umount /data 2>/dev/null || true
umount /dev/block/mmcblk0p15 2>/dev/null || true
umount /tmp/pmos_mnt 2>/dev/null || true

DEV="/dev/block/mmcblk0p15"
if [ ! -b "$DEV" ]; then
  ui_print "! ERROR: $DEV not found!"
  exit 1
fi

ui_print "- Formatting userdata as Linux 3.4 ext4..."
if command -v mke2fs >/dev/null 2>&1; then
  mke2fs -t ext4 -b 4096 -L pmOS_root -O ^metadata_csum,^64bit -F "$DEV" || \
  mke2fs -t ext4 -F "$DEV" || {
    ui_print "! ERROR: mke2fs failed!"
    exit 1
  }
elif command -v make_ext4fs >/dev/null 2>&1; then
  make_ext4fs "$DEV" || {
    ui_print "! ERROR: make_ext4fs failed!"
    exit 1
  }
else
  ui_print "! ERROR: neither mke2fs nor make_ext4fs found!"
  exit 1
fi

ui_print "- Mounting $DEV..."
mkdir -p /tmp/pmos_mnt
mount -t ext4 "$DEV" /tmp/pmos_mnt || {
  ui_print "! ERROR: mount failed!"
  exit 1
}

ui_print "- Extracting rootfs.tar.gz..."
unzip -p "$ZIPFILE" rootfs.tar.gz | tar -xzpf - -C /tmp/pmos_mnt || {
  ui_print "! ERROR: rootfs extraction failed!"
  umount /tmp/pmos_mnt 2>/dev/null || true
  exit 1
}

BOOTDEV="/dev/block/mmcblk0p3"
if [ ! -b "$BOOTDEV" ]; then
  ui_print "! ERROR: $BOOTDEV not found!"
  umount /tmp/pmos_mnt 2>/dev/null || true
  exit 1
fi

ui_print "- Flashing boot.img to mmcblk0p3..."
unzip -p "$ZIPFILE" boot.img > /tmp/pmos_boot.img || {
  ui_print "! ERROR: cannot extract boot.img!"
  umount /tmp/pmos_mnt 2>/dev/null || true
  exit 1
}
dd if=/tmp/pmos_boot.img of="$BOOTDEV" bs=4096 || {
  ui_print "! ERROR: dd boot.img failed!"
  rm -f /tmp/pmos_boot.img
  umount /tmp/pmos_mnt 2>/dev/null || true
  exit 1
}
rm -f /tmp/pmos_boot.img

ui_print "- Syncing and unmounting..."
sync
umount /tmp/pmos_mnt
rmdir /tmp/pmos_mnt 2>/dev/null || true
sync

ui_print " "
ui_print "Done! Reboot system now."
ui_print "PIN: 147147 | USB SSH: user@172.16.42.1"
exit 0
EOF
chmod 755 "$RCKIT/META-INF/com/google/android/update-binary"
sh -n "$RCKIT/META-INF/com/google/android/update-binary"
echo "UPDATE_BINARY_SYNTAX_OK"

rm -f "$OUTDIR/xperia-miro-pmos-xfce-v3-recovery.zip"
(cd "$RCKIT" && zip -0 "$OUTDIR/xperia-miro-pmos-xfce-v3-recovery.zip" rootfs.tar.gz && zip -r -6 "$OUTDIR/xperia-miro-pmos-xfce-v3-recovery.zip" boot.img META-INF)

echo "=== 7. Verify archives & checksums ==="
unzip -t "$OUTDIR/xperia-miro-pmos-xfce-v3-fastboot.zip" | tail -n 5
unzip -t "$OUTDIR/xperia-miro-pmos-xfce-v3-recovery.zip" | tail -n 5

(cd "$OUTDIR" && sha256sum *.zip > SHA256SUMS.txt && sha256sum xperia-miro-pmos-xfce-v3-fastboot.zip xperia-miro-pmos-xfce-v3-recovery.zip > SHA256SUMS-v3.txt)
cat "$OUTDIR/SHA256SUMS.txt"
ls -lh "$OUTDIR"

echo "=== 8. Cleanup WSL temp ==="
rm -rf "$WORK"
df -h /mnt/c /mnt/d
echo "BUILD_FIRMWARE_ALL_DONE"
