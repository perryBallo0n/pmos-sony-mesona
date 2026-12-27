# postmarketOS v25.06 + XFCE 4.20 for Sony Xperia Miro (ST23i / `mesona`)

Полноценный порт **postmarketOS v25.06 (Alpine Linux 3.22, OpenRC)** с рабочим столом **XFCE 4.20** на смартфон **Sony Xperia Miro (`ST23i`, `mesona`, платформа `tamsui`, Qualcomm `MSM7225A`, single-core Cortex-A5 800 MHz `armv7l`, 381 MB usable RAM, 320×480 HVGA `/dev/fb0`)** поверх проверенного ядра **Linux 3.4.0-FXP**.

A full **postmarketOS v25.06 (Alpine Linux 3.22, OpenRC) + XFCE 4.20** port for the **Sony Xperia Miro (`ST23i` / `mesona`)** running on top of the verified **Linux 3.4.0-FXP** kernel.

---

## Связанные репозитории / Related Repositories
- Kernel: [`perryBallo0n/android_kernel_sony_msm7x27a`](https://github.com/perryBallo0n/android_kernel_sony_msm7x27a)
- CyanogenMod 12.1 (Android 5.1.1): [`perryBallo0n/cm12.1-sony-mesona`](https://github.com/perryBallo0n/cm12.1-sony-mesona)

---

## Что работает / Features (v5)
- **Полностью нативный C-рантайм (PR #1 + PR #2)**: все фоновые утилиты (`miro-powerd`, `miro-power-menu`, `miro-lock`, `miro-kbd`, `miro-usb-gui`, `miro-winfit`, `miro-restart2`, `miro-recovery-key`, `miro-rmt-storage`, `miro-bootmenu`, `miro-fbcon`) написаны на C — ноль Python-демонов в оперативной памяти.
- **Рабочий Bluetooth (`BCM4330B1`)**: инициализация чипа `/dev/ttyHS0` через `miro-bt-attach`, мост **`libmiro_bt_mgmt.so`** (MGMT v1.8 ↔ CAF Linux 3.4 MGMT v0.1, обход бага `remove_uuid(BT_UUID_ANY)`), **BlueZ 5.82**, **Blueman** и **PulseAudio A2DP** (LDAC, aptX HD, aptX, SBC, SBC-XQ, FastStream).
- **Долгое нажатие = правый клик**: удержание пальца ~550 мс на разблокированном экране даёт короткий виброотклик 45 мс (`/sys/class/vibrator/pmic-vib/control`) и открывает контекстное меню сразу после отпускания пальца (`miro-powerd`).
- **Интерактивное меню загрузки (3 пункта) и кастомное лого**: `1. postmarketOS (XFCE)` (автозагрузка 5 с), `2. Recovery`, `3. Fastboot (Bootloader)` (`miro-bootmenu.c`), компактный пиксельный логотип с лампочкой и жёлтой надписью `XPERIA` (`/logo.rle`).
- **Живые логи загрузки (`miro-fbcon`)**: корректное принудительное включение подсветки `msmfb_bl0` (`115 → 127`) после закрытия меню загрузки и плавный вывод `dmesg` + OpenRC `rc.log` через `FBIOPAN_DISPLAY`.
- **Тёмная тема и полные иконки по умолчанию**: GTK `Adwaita-dark`, тема окон `Onyx`, полная тема иконок **`Tango`** (`4,281` иконок), режим обоев **`Zoom`** (`image-style=5`).
- **Стабильная работа без ребутов**: собственный открытый C-демон **`miro-rmt-storage`** обслуживает запросы модема (`/boot/modem_fs1`, `fs2`, `fsg`), возвращает `RMT_STORAGE_SEND_STATUS` (`rc=0`) и отпускает `wakelock "rmt_storage"`.
- **Автономная загрузка (Standalone)** с раздела `userdata` (`mmcblk0p15`, `711.6M` usable ext4) и ядра `boot-v5.img` (`mmcblk0p3`). Раздел Android `/system` (`mmcblk0p10`) **не затрагивается**. Форматирование в Recovery использует `mke2fs -E nodiscard` для стабильной работы с eMMC Sony.
- **Сервис перезагрузки OpenRC (`miro-reboot-target`)**: в shutdown runlevel для надёжного входа в `Recovery` / `Fastboot` прямо из меню питания (`miro-power-menu`).
- **ZRAM 192 МБ** (`05-miro-zram.start`, приоритет `100`, `vm.swappiness=80`, `vm.page-cluster=0`).
- **XFCE 4.20**: Whisker Menu, Thunar, Mousepad, xfce4-terminal, Ristretto, Task Manager, App Finder, `xarchiver`, `xfce4-screenshooter`, `xfce4-notifyd`, `xfce4-clipman-plugin`, `xfce4-power-manager`.
- **Wi-Fi (`bcmdhd` BCM4330B1)** через `NetworkManager` / `nm-applet` с рабочими секретами (`gnome-keyring-daemon`) и RTNL-фильтром для Linux 3.4 (`libmiro_nm_fix.so`).
- **Экран входа/блокировки** (`miro-lock` + setuid `miro-checkpw`) и **кнопка питания** (гашение/пробуждение экрана и меню питания при удержании, `miro-powerd`).
- **Звук**: ALSA `/dev/snd/*` + **PulseAudio** (`miro_out`, `enable-memfd = no`), аппаратные кнопки громкости (`±4 dB`) и автопереключение динамик ↔ наушники 3.5 мм.
- **Передача файлов по USB**: SFTP, автомонтирование 2.0 ГБ FAT32 (`mmcblk0p16`) в `/home/user/Storage` и GUI-переключатель **USB Mode** (`0fce:7146` RNDIS ↔ `0fce:e146` USB Flash Drive).
- **Постоянные фиксы совместимости с Linux 3.4**: `libmiro_compat.so`, `libmiro_nm_fix.so`, `libmiro_fb_fix.so`, `libmiro_bt_mgmt.so`.

---

## Нижние сенсорные кнопки / Capacitive Bottom Buttons
Обрабатываются в `miro-powerd` (и отфильтровываются от Xorg в `libmiro_fb_fix.so`, отключены при блокировке экрана):

| Кнопка | Короткое нажатие (< 0.6 s) | Долгое нажатие (≥ 0.6 s) |
|---|---|---|
| **Назад / Back** | `Alt+Left` | `Escape` |
| **Домой / Home** | Whisker Menu | Показать рабочий стол (`Ctrl+Alt+D`) |
| **Меню / Menu** | Экранная клавиатура (`miro-kbd-toggle`) | Клавиша `Menu` |

---

## Учётные данные / Default Credentials
- **User:** `user`
- **Password / PIN:** `147147`
- **USB SSH / SFTP (RNDIS):** `ssh user@172.16.42.1` (хост-ключи SSH генерируются заново при первой загрузке)

---

## Установка / Installation

### Основной способ: TWRP / CWM Recovery (`xperia-miro-pmos-xfce-v5-recovery.zip`)
1. Скопируйте `xperia-miro-pmos-xfce-v5-recovery.zip` на SD-карту и перезагрузитесь в Recovery (зажать **Vol-** при включении или выбрать пункт `2. Recovery` в меню загрузки).
2. Установите архив — скрипт сам отформатирует `mmcblk0p15` в Linux 3.4 ext4 (`-E nodiscard`), распакует `rootfs.tar.gz` и прошьёт `boot.img` в `mmcblk0p3`.
3. Выберите **Reboot System**.

### Обновление только ядра / меню загрузки: Fastboot (`boot-v5.img`)
> **Примечание:** загрузчик Sony S1 Fastboot не поддерживает прошивку больших образов `userdata.img` (лимит `max-download-size`, неподдерживаемый chunk `0xcac2` и сброс всего раздела на каждом `-S` чанке). Поэтому полная установка выполняется через **Recovery ZIP**, а через Fastboot прошивается только `boot-v5.img`.

```sh
fastboot flash boot boot-v5.img
fastboot reboot
```

### Возврат в Android / Returning to Android
Раздел `/system` (`mmcblk0p10`) не изменяется — для возврата достаточно прошить обратно ваш бэкап `boot.img` от Android (`fastboot flash boot boot_backup.img`) и при необходимости выполнить wipe `/data` в Recovery.

---

## Структура репозитория / Repository Layout
- `src/` — C-исходники и скрипты кросс-компиляции (`miro-powerd.c`, `miro-bt-attach.c`, `libmiro_bt_mgmt.c`, `miro-bootmenu.c`, `miro-fbcon.c`, `miro-rmt-storage.c`, `miro-power-menu.c`, `miro-lock.c`, `miro-kbd.c`, `miro-usb-gui.c`, `miro-winfit.c`, `miro-checkpw.c`, `miro-restart2.c`, `miro-recovery-key.c`, `libmiro_compat.so`, `libmiro_nm_fix.so`, `libmiro_fb_fix.so`).
- `scripts/` — shell-утилиты (`miro-usb-mode`, `miro-kbd-toggle`, `miro-request-reboot`, `miro-reboot-target`, `xflock4`) и сборка (`build_boot_final.sh`, `build_firmware.sh`).
- `configs/` — OpenRC `local.d` (включая `18-miro-bluetooth.start`), `miro-initramfs.init`, `miro-powerd.conf`, Xorg, Polkit, doas, ALSA/PulseAudio, GTK3 (`Adwaita-dark` + `Tango`) и XFCE XML-конфиги (`image-style=5`).

### Сборка программ и загрузочного образа

В Alpine ARMv7 установите `build-base`, `pkgconf`, `libx11-dev`, `libxtst-dev`, `cairo-dev`, `gtk+3.0-dev`, `linux-headers` и `xfconf-dev`. Из корня репозитория: `sh src/build_runtime.sh`. Для кросс-сборки задайте `CC` и `PKG_CONFIG` для ARMv7/musl. Сборщик прошивки ожидает программы в `build/miro-runtime` или `MIRO_NATIVE_DIR`.

`sh scripts/build_boot_final.sh boot-pmos-final.img` упаковывает собранное ядро из `CM_TREE` (по умолчанию `/root/cm12.1`). Нужен `mkbootfs` из дерева сборки или путь `MIRO_MKBOOTFS`. Передайте результат сборщику прошивки через `BOOT_IMG`.
