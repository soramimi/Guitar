#!/bin/sh
set -eu

root=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
share=${1:?missing staging directory}/usr/share

install -Dm644 "$root/packaging/guitar.desktop" "$share/applications/guitar.desktop"
install -Dm644 "$root/LinuxDesktop/guitar.appdata.xml" "$share/metainfo/jp.soramimi.Guitar.metainfo.xml"
install -Dm644 "$root/LinuxDesktop/Guitar.svg" "$share/icons/hicolor/scalable/apps/guitar.svg"
install -Dm644 "$root/src/resources/image/guitar.png" "$share/icons/hicolor/256x256/apps/guitar.png"

if [ "${2:-}" = "--deb" ]; then
    # Keep old pins and absolute icon paths working without a second menu item.
    set -C  # Do not overwrite guitar.desktop on a case-insensitive filesystem.
    sed '/^\[Desktop Entry\]$/a NoDisplay=true' "$share/applications/guitar.desktop" \
        > "$share/applications/Guitar.desktop"
    mkdir -p "$share/icons/guitar"
    ln -s ../hicolor/scalable/apps/guitar.svg "$share/icons/guitar/Guitar.svg"
fi
