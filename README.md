# postmarketOS v25.06 (XFCE 4.20 + Sxmo) for Sony Xperia Miro (ST23i / `mesona`)

Полноценный порт **postmarketOS v25.06 (Alpine Linux 3.22, OpenRC)** с двумя окружениями — **XFCE 4.20** и лёгким **Sxmo (Simple X Mobile: `dwm` + `sxmo-dmenu` + `st` + `lisgd`)** — на смартфон **Sony Xperia Miro (`ST23i`, `mesona`, платформа `tamsui`, Qualcomm `MSM7225A`, single-core Cortex-A5 800 MHz `armv7l`, 381 MB usable RAM, 320×480 HVGA `/dev/fb0`)** поверх проверенного ядра **Linux 3.4.0-FXP**.

A full **postmarketOS v25.06 (Alpine Linux 3.22, OpenRC)** port with dual desktop environments (**XFCE 4.20** and **Sxmo / `dwm` + `lisgd`**) for the **Sony Xperia Miro (`ST23i` / `mesona`)** running on **Linux 3.4.0-FXP**.

---

## Связанные репозитории / Related Repositories
- Kernel: [`perryBallo0n/android_kernel_sony_msm7x27a`](https://github.com/perryBallo0n/android_kernel_sony_msm7x27a)
- CyanogenMod 12.1 (Android 5.1.1): [`perryBallo0n/cm12.1-sony-mesona`](https://github.com/perryBallo0n/cm12.1-sony-mesona)

---

## Что нового в v6 / What's New in v6
- **Два DE: XFCE 4.20 + Sxmo (Simple X Mobile)**:
  - Лёгкий X11-стек Sxmo (`sxmo-dwm`, `sxmo-dmenu`, `sxmo-st`, `lisgd`, `xsetroot`): свободно **183 МиБ ОЗУ** против 108 МиБ в XFCE.
  - Переключение в одно нажатие прямо на экране входа/блокировки (`DE: XFCE 4.20` ↔ `DE: Sxmo`), а также из меню XFCE (`System → Switch to Sxmo`) и из `sxmo-dmenu` (`Switch to XFCE 4.20`).
  - Умная кнопка **Домой** (`miro-home-menu`): открывает Whisker Menu в XFCE и `miro-sxmo-menu` в Sxmo.
- **Переделанный экран входа/блокировки (`miro-lock`)**:
  - Чистая **двухколоночная вёрстка для горизонтали (`480×320`)** — часы/PIN/кнопка DE/Clear/Sleep слева, симметричная клавиатура `3×4` справа.
  - Встроенный переключатель **`DE: XFCE` ↔ `DE: Sxmo`** в обеих ориентациях (переключение происходит сразу после ввода PIN без повторной авторизации).
- **Поворот экрана (`Portrait 320×480 ↔ Landscape 480×320`)**:
  - Утилита **`miro-rotate`** (setuid-root C) меняет `Option "Rotate" "CW"` + `CalibrationMatrix` тача и быстро перезапускает Xorg без повторного ввода PIN.
  - `miro-winfit`, `miro-lock`, `miro-sensors` и `miro-arcade` автоматически подстраиваются под `DisplayWidth`/`DisplayHeight`.
- **Настоящий задний LED-фонарик (`miro-torch`)**:
  - Прямое управление драйвером вспышки **LM3561** на I2C-0 (`0x53`, регистры `0xA0`/`0xE0`) + GPIO `85`/`84` (ярлык **Utilities → Flashlight** и кнопка внутри **Sensors**).
- **Панель датчиков (`miro-sensors`)**:
  - Живой 2D-уровень (`bma250`), компас (`akm8975`), датчик приближения (`qpdss702`), батарея (`%`, `mV`, `°C`), частота/governor CPU и кнопка фонарика. Датчики включаются при открытии и **автоматически выключаются при закрытии**.
- **Ретро-аркада 3-в-1 (`miro-arcade`)**:
  - Нативный C + Cairo сборник **Tetris**, **Snake** и **2048** с тач-кнопками, свайпами, поддержкой обеих ориентаций и сохранением рекордов (`~/.local/share/miro-arcade.scores`).
- **Энергосбережение и быстрая загрузка**:
  - CPU зафиксирован в безопасном заводском диапазоне **245–800 МГц** (устранён нестабильный разгон ядра FXP до `1305.6 МГц`, вызывавший зависания), governor `ondemand` во время работы (`04-miro-cpufreq.start`) и `powersave` во сне (`miro-powerd`).
  - Отключены дублирующиеся/ошибочные сервисы OpenRC (`zram-init`, `udev*`, `rfkill`), выставлен `clock_systohc="NO"` в `hwclock`.
  - Исправлен `audio route failed` в `miro-powerd` (`audio route -> speaker (dev=6)`).
- **Индикатор громкости OSD (`xfce4-notifyd`)**: при нажатии `Vol+`/`Vol-` `miro-powerd` выводит полоску громкости (`0–100%`) с динамической иконкой `Tango` и заменой предыдущего уведомления без спама.
- **Единый скрипт сборки**: `src/build_runtime.sh` собирает все нативные C-компоненты, а `scripts/make_logo_rle.py` генерирует `/logo.rle` из любого изображения.

## Также сохранено из v5
- **Полностью нативный C-рантайм** (PR #1 + PR #2 от `@xtalia`, ноль Python-демонов).
- **Рабочий Bluetooth (`BCM4330B1`)**: `miro-bt-attach` + мост `libmiro_bt_mgmt.so` (MGMT v1.8 ↔ CAF 3.4 MGMT v0.1) + BlueZ 5.82 + Blueman + PulseAudio A2DP.
- **Правый клик долгим нажатием** (~550 мс + короткое вибро 45 мс через `/sys/class/vibrator/pmic-vib/control`).
- **Интерактивное меню загрузки (3 пункта)** (`XPERIA MIRO`, пункты `postmarketOS`, `Recovery`, `Fastboot`) + кастомный логотип (`/logo.rle`) + **тёплый жёлтый диод** во время загрузки.
- **Живые логи загрузки (`miro-fbcon`)** с принудительным включением подсветки `msmfb_bl0`.
- **Тёмная тема (`Adwaita-dark` + `Onyx`)**, иконки **`Tango`**, обои **`Zoom`** (`image-style=5`).
- **Стабильный модем (`miro-rmt-storage`)**, ZRAM 192 МБ, Wi-Fi (`bcmdhd`), звук ALSA/PulseAudio, `miro-usb-gui` (RNDIS ↔ USB Flash).

---

## Управление жестами в Sxmo (`lisgd`)
| Жест / кнопка | Действие |
|---|---|
| Кнопка **Домой** или свайп **вправо от левого края** | Меню Sxmo |
| Свайп **вверх от нижнего края** | Показать / скрыть экранную клавиатуру |
| Свайп **влево от правого края** | Закрыть текущее окно (`Alt+Shift+C`) |
| Свайп **вниз от верхнего края** | Следующее окно (`Alt+J`) |

## Нижние сенсорные кнопки / Capacitive Bottom Buttons
| Кнопка | Короткое нажатие (< 0.6 s) | Долгое нажатие (≥ 0.6 s) |
|---|---|---|
| **Назад / Back** | `Alt+Left` | `Escape` |
| **Домой / Home** | Whisker Menu (XFCE) / Sxmo Menu (Sxmo) | Показать рабочий стол (`Ctrl+Alt+D`) |
| **Меню / Menu** | Экранная клавиатура (`miro-kbd-toggle`) | Клавиша `Menu` |

---

## Учётные данные / Default Credentials
- **User:** `user`
- **Password / PIN:** `147147`
- **USB SSH / SFTP (RNDIS):** `ssh user@172.16.42.1` (хост-ключи SSH генерируются заново при первой загрузке)

---

## Установка / Installation

### Основной способ: TWRP / CWM Recovery (`xperia-miro-pmos-xfce-v6-recovery.zip`)
1. Скопируйте `xperia-miro-pmos-xfce-v6-recovery.zip` на SD-карту и перезагрузитесь в Recovery (зажать **Vol-** при включении или выбрать пункт `2. Recovery` в меню загрузки).
2. Установите архив — скрипт сам отформатирует `mmcblk0p15` в Linux 3.4 ext4 (`-E nodiscard`), распакует `rootfs.tar.gz` и прошьёт `boot-v6.img` в `mmcblk0p3`.
3. Выберите **Reboot System**.

### Обновление только ядра / меню загрузки: Fastboot (`boot-v6.img`)
> Загрузчик Sony S1 Fastboot не поддерживает прошивку больших образов `userdata.img`. Полная установка выполняется через **Recovery ZIP**, а через Fastboot прошивается только `boot-v6.img`:
```sh
fastboot flash boot boot-v6.img
fastboot reboot
```

### Возврат в Android / Returning to Android
Раздел `/system` (`mmcblk0p10`) не изменяется — для возврата достаточно прошить обратно ваш бэкап `boot.img` от Android и при необходимости выполнить wipe `/data` в Recovery.

---

## Сборка из исходников / Building
В Alpine ARMv7 установите `build-base`, `pkgconf`, `libx11-dev`, `libxtst-dev`, `cairo-dev`, `gtk+3.0-dev`, `linux-headers` и `xfconf-dev`, затем запустите:
```sh
sh src/build_runtime.sh
```
Для кросс-сборки задайте `CC` и `PKG_CONFIG` для ARMv7/musl. Для генерации `/logo.rle`:
```sh
python3 scripts/make_logo_rle.py input.png logo.rle [preview.png]
```
