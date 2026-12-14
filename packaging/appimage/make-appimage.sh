#!/bin/bash
# Package the release build in the caller's directory. CI supplies its own tools.
set -euo pipefail
umask 022

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tools=$(cd "${1:-$here}" && pwd)
output=$PWD/Guitar-x86_64.AppImage
work=$(mktemp -d "$PWD/.appimage.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"

install -Dm755 "$root/_bin/Guitar" AppDir/usr/bin/Guitar
for plugin in libfiletypeplugin.so libincrementalsearchplugin.so; do
    install -Dm644 "$root/lib/soramimi.jp/$plugin" "AppDir/usr/lib/soramimi.jp/$plugin"
done
strip AppDir/usr/bin/Guitar AppDir/usr/lib/soramimi.jp/*.so

install -Dm644 "$here/Guitar.desktop" AppDir/usr/share/applications/guitar.desktop
install -Dm644 "$root/LinuxDesktop/guitar.appdata.xml" AppDir/usr/share/metainfo/jp.soramimi.Guitar.metainfo.xml
install -Dm644 "$root/LinuxDesktop/Guitar.svg" AppDir/usr/share/icons/hicolor/scalable/apps/guitar.svg
install -Dm644 "$root/src/resources/image/guitar.png" AppDir/usr/share/icons/hicolor/256x256/apps/guitar.png
# appimagetool generates .DirIcon from the root PNG matching Icon=guitar.
install -m644 "$root/src/resources/image/guitar.png" AppDir/guitar.png

# Validate locally without depending on screenshot hosts.
appstreamcli validate-tree --no-net AppDir
export LDAI_NO_APPSTREAM=1
export APPIMAGE_EXTRACT_AND_RUN=1
export PATH="$tools:$PATH"
QMAKE=$(command -v qmake6)
export QMAKE
export QML_SOURCES_PATHS=""
"$tools/linuxdeploy-x86_64.AppImage" --appdir AppDir --plugin qt --output appimage

./Guitar-x86_64.AppImage --appimage-extract >/dev/null
test -f squashfs-root/guitar.desktop
test -f squashfs-root/usr/share/metainfo/jp.soramimi.Guitar.metainfo.xml
file -L squashfs-root/.DirIcon
test "$(file -Lb --mime-type squashfs-root/.DirIcon)" = image/png
cmp "$root/src/resources/image/guitar.png" squashfs-root/.DirIcon
mv Guitar-x86_64.AppImage "$output"
