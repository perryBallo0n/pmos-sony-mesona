# postmarketOS v25.06 + XFCE 4.20 for Sony Xperia Miro (ST23i / `mesona`)

Полноценный порт **postmarketOS v25.06 (Alpine Linux 3.22, OpenRC)** с рабочим столом **XFCE 4.20** на смартфон **Sony Xperia Miro (`ST23i`, `mesona`, платформа `tamsui`, Qualcomm `MSM7225A`, single-core Cortex-A5 800 MHz `armv7l`, 381 MB usable RAM, 320×480 HVGA `/dev/fb0`)** поверх проверенного ядра **Linux 3.4.0-FXP**.

A full **postmarketOS v25.06 (Alpine Linux 3.22, OpenRC) + XFCE 4.20** port for the **Sony Xperia Miro (`ST23i` / `mesona`)** running on top of the verified **Linux 3.4.0-FXP** kernel.

---

## Связанные репозитории / Related Repositories
- Kernel: [`perryBallo0n/android_kernel_sony_msm7x27a`](https://github.com/perryBallo0n/android_kernel_sony_msm7x27a)
- CyanogenMod 12.1 (Android 5.1.1): [`perryBallo0n/cm12.1-sony-mesona`](https://github.com/perryBallo0n/cm12.1-sony-mesona)

---

## Что работает / Features (v4)
- **Стабильная работа без ребутов**: собственный открытый C-демон **`miro-rmt-storage`** обслуживает запросы модема (`/boot/modem_fs1`, `fs2`, `fsg`), возвращает `RMT_STORAGE_SEND_STATUS` (`rc=0`) и отпускает `wakelock "rmt_storage"`.
- **Автономная загрузка** с раздела `userdata` (`mmcblk0p15`, `711.6M` usable ext4) и ядра `boot.img` (`mmcblk0p3`). Раздел Android `/system` (`mmcblk0p10`) **не затрагивается**.
- **Живые логи загрузки** (`miro-fbcon`) и исправленная цветопередача `msm_fb` (`libmiro_fb_fix.so`).
- **ZRAM 192 МБ** (`05-miro-zram.start`, приоритет `100`, `vm.swappiness=80`, `vm.page-cluster=0`).
- **XFCE 4.20**: Whisker Menu, Thunar, Mousepad, xfce4-terminal, Ristretto, Task Manager, App Finder, `xarchiver`, `xfce4-screenshooter`, `xfce4-notifyd`, `xfce4-clipman-plugin`, `xfce4-power-manager`.
- **Рабочие кнопки Перезагрузка и Выключение** в меню `Log out user` (polkit `org.xfce.session.*`).
- **Скрыт пустой XFCE PolicyKit Agent** (`~/.config/autostart/xfce-polkit.desktop`).
- **Корректная смена и масштабирование обоев**: режим `Scaled` (`image-style=4`, вписываются в `320×480` без обрезки) + синхронизация `monitor0 → monitordefault` утилитой `miro-winfit`.
- **Удобная прокрутка списков без перетаскивания окон**: `-GtkWidget-window-dragging: false`, широкие постоянные скроллбары (`14×28`), `GTK_OVERLAY_SCROLLING=0`, `DndDragThreshold=28`.
- **Лёгкие приложения**: **NetSurf** (браузер), **Zathura** (PDF via poppler), **mpg123** (аудиоплеер), **xdotool**.
- **Wi-Fi (`bcmdhd` BCM4330B1)** через `NetworkManager` / `nm-applet` с рабочими секретами (`gnome-keyring-daemon`) и RTNL-фильтром для Linux 3.4 (`libmiro_nm_fix.so`).
- **Экран входа/блокировки** (`miro-lock` + setuid `miro-checkpw`) и **кнопка питания** (гашение и пробуждение экрана, `miro-powerd`).
- **Автосон и питание**: предварительное затемнение перед сном (`IDLE_TIMEOUT=120s`, от USB `300s`, настройка в `/etc/miro-powerd.conf`), уважение XFCE Presentation Mode, ползунок яркости и процент батареи в панели (`power-manager-plugin`), LED-индикация заряда/батареи (зелёный ≥90% на зарядке, жёлтый 15–89%, красный <15%, мигающий красный при разряде ≤15%).
- **Звук**: ALSA `/dev/snd/*` + **PulseAudio** (`miro_out`, `enable-memfd = no`), аппаратные кнопки громкости (`±4 dB`) и автопереключение динамик ↔ наушники 3.5 мм.
- **Передача файлов по USB**: SFTP, автомонтирование 2.0 ГБ FAT32 (`mmcblk0p16`) в `/home/user/Storage` и GUI-переключатель **USB Mode** (`0fce:7146` RNDIS ↔ `0fce:e146` USB Flash Drive).
- **Тач-оптимизация под 320×480**: экранная клавиатура (`miro-kbd`), одиночный тап в Thunar/на рабочем столе, компактный GTK3 CSS и автоподгонка окон (`miro-winfit`).
- **Постоянные фиксы совместимости с Linux 3.4**: `libmiro_compat.so` (`statx`, `faccessat`, `getrandom`, `getentropy`), `libmiro_nm_fix.so` (`sd_uid_get_sessions`, RTNL attribute sanitizer), `libmiro_fb_fix.so` (`msm_fb` RGBA + фильтр нижних сенсорных кнопок).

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
- Временный отладочный порт `telnetd` (2323) отключён.

---

## Установка / Installation

### Способ 1: Fastboot (`xperia-miro-pmos-xfce-v4-fastboot.zip`)
1. Переведите телефон в режим **Fastboot**: выключите → зажмите **Vol+** → подключите USB (синий светодиод).
2. Распакуйте архив и запустите:
   - Windows: `flash.bat`
   - Linux/macOS: `./flash.sh`
   - Или вручную:
     ```sh
     fastboot flash boot boot.img
     fastboot flash userdata userdata.img
     fastboot reboot
     ```
3. Дождитесь экрана входа и введите PIN `147147` + `OK`.

### Способ 2: TWRP / CWM Recovery (`xperia-miro-pmos-xfce-v4-recovery.zip`)
1. Скопируйте архив на SD-карту и перезагрузитесь в Recovery.
2. Установите `xperia-miro-pmos-xfce-v4-recovery.zip` (скрипт сам отформатирует `mmcblk0p15` в Linux 3.4 ext4 без `metadata_csum`/`64bit`, распакует `rootfs.tar.gz` и прошьёт `boot.img` в `mmcblk0p3`).
3. Выберите **Reboot System**.

### Возврат в Android / Returning to Android
Раздел `/system` (`mmcblk0p10`) не изменяется — для возврата достаточно прошить обратно ваш бэкап `boot.img` от Android (`fastboot flash boot boot_backup.img`) и при необходимости выполнить `fastboot erase userdata` / wipe `/data` в Recovery.

---

## Структура репозитория / Repository Layout
- `src/` — C-исходники и скрипты кросс-компиляции (`miro-rmt-storage.c`, `libmiro_compat.so`, `libmiro_nm_fix.so`, `libmiro_fb_fix.so`, `miro-checkpw`, `miro-fbcon`).
- `scripts/` — shell-утилиты (`miro-usb-mode`, `miro-kbd-toggle`, `xflock4`) и сборка (`build_boot_final.sh`, `build_firmware.sh`).
- `configs/` — OpenRC `local.d`, `miro-powerd.conf`, Xorg, Polkit, doas, ALSA/PulseAudio, GTK3 CSS и XFCE XML-конфиги.

### Сборка программ и загрузочного образа

В Alpine ARMv7 установите `build-base`, `pkgconf`, `libx11-dev`, `libxtst-dev`, `cairo-dev`, `gtk+3.0-dev`, `linux-headers` и `xfconf-dev`. Из корня репозитория: `sh src/build_runtime.sh`. Для кросс-сборки задайте `CC` и `PKG_CONFIG` для ARMv7/musl. Сборщик прошивки ожидает программы в `build/miro-runtime` или `MIRO_NATIVE_DIR`.

`sh scripts/build_boot_final.sh boot-pmos-final.img` упаковывает собранное ядро из `CM_TREE` (по умолчанию `/root/cm12.1`). Нужен `mkbootfs` из дерева сборки или путь `MIRO_MKBOOTFS`. Передайте результат сборщику прошивки через `BOOT_IMG`. Python для упаковки не нужен.

Личные данные (пароли Wi-Fi, SSH-ключи, содержимое `/home/user/Storage`, кэши и логи) из образов и репозитория удалены.

### Питание в XFCE

Откройте **Питание Miro** в меню приложений или удерживайте кнопку питания около секунды на разблокированном телефоне. Короткое нажатие по-прежнему гасит или будит экран. Меню предлагает выключение, перезагрузку, Recovery и Fastboot; каждое действие требует подтверждения. Fastboot зависит от загрузчика Sony. Если программный переход не работает, выключите телефон и подключите USB с зажатой **Vol+**.

### TWRP внутри boot.img (Xperia Miro / ST23i)

В `TWRP_miro.zip` используется только `recovery.tar`; Android-установщик не запускается. Вариант запускается удержанием **Vol−** с момента включения, обычная загрузка работает без нажатия. Дополнительный аргумент ядра `miro.recovery=1` также выбирает TWRP. Если корень postmarketOS не монтируется, загрузчик initramfs открывает TWRP. Для возврата в обычный режим перезапустите телефон без удержания кнопки.

Для одноразового входа из postmarketOS выполните `doas mkdir -m 700 /var/lib/miro-recovery-once` и `doas reboot`. Перед запуском TWRP запрос удаляется, а корневой раздел размонтируется.

Встроенное FAT32-хранилище (`mmcblk0p16`) автоматически монтируется только для чтения. **Install** открывает его сразу; в **Advanced → File Manager** оно доступно по пути `/internal_sd`. В списке томов для монтирования и очистки его нет; в карту разделов TWRP включена только внешняя microSD. В **Advanced → Terminal Command** можно проверить `/dev/block/mmcblk0` и `mmcblk0p15` (`sfdisk --dump`, `e2fsck -fn`); изменение разметки делайте только после внешнего бэкапа. ADB выключен.

Android-прошивка, записывающая `boot.img`, заменит и встроенный TWRP. Чтобы сохранить доступ к TWRP после перехода на Android, нужен совмещённый образ на основе `boot.img` выбранной Android-прошивки. Образ postmarketOS его не заменяет.

Сборка на компьютере, где есть Python 3 и ARMv7-кросс-компилятор:

```sh
cc -std=c11 -O2 src/miro-mkbootelf.c -o miro-mkbootelf
arm-linux-musleabihf-gcc -O2 -static src/miro-recovery-key.c -o miro-recovery-key
python3 scripts/build_miro_twrp_boot.py \
  --firmware xperia-miro-pmos-xfce-v4-recovery.zip --twrp TWRP_miro.zip \
  --key-detector miro-recovery-key --packer miro-mkbootelf --output out/miro-twrp
```

Результат — `boot-twrp.img` и `boot-original.img` для отката. На телефоне проверьте Fastboot вручную (выключить, **Vol+** и подключить USB) до записи. Для проверки меняется только `boot`: не прошивайте `userdata` и не устанавливайте полный ZIP. Проверьте обычную загрузку, вход по Vol−, экран и сенсор TWRP, отсутствие `/data` и `/boot` в списке томов и доступ к терминалу. Откат — `fastboot flash boot boot-original.img`.

`--strip-serial` удаляет `androidboot.serialno` из нового образа. Копия `boot-original.img` намеренно исходная; не публикуйте её. Перед распространением бинарного образа проверьте наличие точных исходников ядра, TWRP и прочих включённых компонентов и выполните их лицензионные условия.
