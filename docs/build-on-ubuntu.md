# Building Guitar on Ubuntu

This guide explains how to build Guitar on Ubuntu and other Debian-based Linux distributions.

Build the main application and all three required plugins.

| Project | Location | Output |
|---|---|---|
| FileTypePlugin (libmagic based file type detection) | `subprojects/FileTypePlugin` | `lib/soramimi.jp/` |
| IncrementalSearchPlugin (MeCab based incremental search) | `subprojects/IncrementalSearchPlugin` | `lib/soramimi.jp/` |
| DarkStylePlugin (theme rendering) | `subprojects/QtDarkStyle` | `lib/soramimi.jp/` |
| Guitar (main application) | repository root | `_bin/Guitar` |

## Prerequisites

```bash
sudo apt install \
  build-essential ruby git \
  autoconf automake libtool \
  qmake6 qt6-base-dev qt6-svg-dev libqt6svg6-dev libqt6core5compat6-dev \
  zlib1g-dev libzstd-dev zstd \
  libssl-dev libsodium-dev libcurl4-openssl-dev libsecret-1-dev \
  libgl1-mesa-dev
```

- `ruby` runs the build scripts (`scripts/make_all.rb`, `prepare.rb`).
- `autoconf`, `automake` and `libtool` are used to build libmagic (`file`) and oniguruma bundled with FileTypePlugin.
- IncrementalSearchPlugin uses the bundled MeCab and requires `iconv`, `gzip`, `zstd` and `perl` to prepare the embedded dictionary. No system MeCab installation is required.

## Clone the Repository

Use `--recurse-submodules` to fetch the required QtDarkStyle submodule into `subprojects/QtDarkStyle`. The submodule URL in `.gitmodules` uses SSH, so this command requires GitHub SSH access.

```bash
git clone --recurse-submodules https://github.com/soramimi/Guitar.git
cd Guitar
```

For an existing clone, run this command from the Guitar repository root.

```bash
git submodule update --init --recursive
```

If you use HTTPS without SSH keys, clone Guitar without `--recurse-submodules` and run the following command from the repository root. It also works for an existing clone and applies the URL rewrite only to this command.

```bash
git -c "url.https://github.com/.insteadOf=git@github.com:" submodule update --init --recursive
```

## Build Everything (Recommended)

If you do not want to set up the build environment yourself, just run:

```bash
ruby scripts/make_all.rb
```

This script cleans `_bin`, `lib` and `_build`, runs `prepare.rb` (generates `version.c` etc.), and then builds, in order:

1. FileTypePlugin (`subprojects/FileTypePlugin/build-gcc.sh`)
2. IncrementalSearchPlugin (`subprojects/IncrementalSearchPlugin/build-gcc.sh`)
3. DarkStylePlugin (`scripts/gcc_make_darkstyleplugin.sh`)
4. Guitar (`scripts/gcc_make_guitar_app.sh`)

Only the release configuration is built by default. To also build the debug configuration, set `$make_debug = true` in `scripts/make_all.rb`.

After a successful build, run:

```bash
_bin/Guitar
```

(The debug build is `_bin/Guitard`.) The plugins are placed in `lib/soramimi.jp/`.

## Build Manually

The following is what `make_all.rb` does. Each script honors these environment variables:

- `QMAKE` : qmake executable (default: `qmake6`)
- `NO_DEBUG=1` : skip the debug build
- `NO_RELEASE=1` : skip the release build

Note that the scripts below build both debug and release unless told otherwise. `NO_DEBUG=1` is used in the examples to build release only.

### 1. Run the Preparation Script

```bash
ruby prepare.rb
```

### 2. Build FileTypePlugin

```bash
cd subprojects/FileTypePlugin
NO_DEBUG=1 bash build-gcc.sh
cd ../..
```

This builds libmagic (`file`), oniguruma, and the plugin itself.
An error such as `'sandbox' undeclared` while building `file` is expected and can be ignored. Only the libmagic library is needed, not the `file` command.

### 3. Build IncrementalSearchPlugin

```bash
cd subprojects/IncrementalSearchPlugin
NO_DEBUG=1 bash build-gcc.sh
cd ../..
```

The script first builds the bundled MeCab with `--enable-utf8-only`. It converts IPADIC to UTF-8 and uses the resulting `mecab/mecab/src/mecab-dict-index` to generate both the full dictionary and the reading-only dictionary. It then compresses the reading-only dictionary and embeds it in the plugin.

### 4. Build DarkStylePlugin

```bash
NO_DEBUG=1 bash scripts/gcc_make_darkstyleplugin.sh
```

The script copies `libdarkstyleplugin.so` from `subprojects/QtDarkStyle/_bin/` to `lib/soramimi.jp/`.

### 5. Build Guitar

```bash
NO_DEBUG=1 bash scripts/gcc_make_guitar_app.sh
```

The build is done in `_build/` and the executable is written to `_bin/`.

## Build a Debian package

After building Guitar and all three plugins, run the following from the repository root in the same build environment.

```bash
ruby packaging/deb/mk-deb.rb
dpkg-deb -f "packaging/deb/$(ruby packaging/deb/debname.rb)" Depends
```

The packaging script runs `dpkg-shlibdeps` from `dpkg-dev` (installed by `build-essential`) on Guitar and all three plugins. It uses the build system's package metadata to determine shared library dependencies and adds `qt6-qpa-plugins`, `git` and `desktop-file-utils` explicitly.
