#!/bin/bash
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
project="$root/subprojects/QtDarkStyle"
dest="$root/lib/soramimi.jp"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
mkdir -p "$dest"

build_plugin() {
    local config=$1 name="libdarkstyleplugin$2.so"
    mkdir "$build/$config"
    cd "$build/$config"
    "${QMAKE:-qmake6}" "$project/DarkStylePlugin.pro" "CONFIG+=$config"
    make -j8
    install -m755 "$project/_bin/$name" "$dest/$name.tmp"
    mv -f "$dest/$name.tmp" "$dest/$name"
}

if [[ -z ${NO_DEBUG:-} ]]; then build_plugin debug d; fi
if [[ -z ${NO_RELEASE:-} ]]; then build_plugin release ""; fi
