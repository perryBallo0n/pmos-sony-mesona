#!/bin/sh
set -eu

src=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out=${1:-build/miro-runtime}
cc=${CC:-cc}
pc=${PKG_CONFIG:-pkg-config}
mkdir -p "$out"

build() {
    name=$1
    shift
    cflags=
    libs=
    if [ "$#" -gt 0 ]; then
        cflags=$("$pc" --cflags "$@")
        libs=$("$pc" --libs "$@")
    fi
    $cc -std=c11 -O2 -Wall -Wextra ${CPPFLAGS:-} ${CFLAGS:-} $cflags \
        "$src/$name.c" ${LDFLAGS:-} -o "$out/$name" $libs -lm
}

build miro-powerd
build miro-power-menu gtk+-3.0
build miro-restart2
build miro-recovery-key
build miro-bootmenu
build miro-fbcon
build miro-rmt-storage
build miro-bt-attach
build miro-torch
build miro-rotate
build miro-session
build miro-lock x11 cairo
build miro-kbd x11 xtst cairo
build miro-usb-gui x11 cairo
build miro-sensors x11 cairo
build miro-arcade x11 cairo
sh "$src/build_winfit.sh" "$out/miro-winfit"
