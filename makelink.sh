#!/bin/bash
cd "$(dirname "$0")"
pushd lib/soramimi.jp
ln -sf ../../subprojects/QtDarkStyle/_bin/libdarkstyleplugin.so
ln -sf ../../subprojects/QtDarkStyle/_bin/libdarkstyleplugind.so
popd

