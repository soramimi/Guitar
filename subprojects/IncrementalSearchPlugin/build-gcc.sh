#!/bin/bash
set -euo pipefail

# このスクリプト内の相対パスが安定するよう、リポジトリのルートへ移動する。
BASEDIR=$(realpath $(dirname $0))
pushd $BASEDIR

# 環境変数で qmake を上書きできるようにし、未指定時は qmake6 を使う。
: "${QMAKE:=qmake6}"

# 同梱している MeCab と辞書生成ツールをソースからビルドする。
pushd mecab/mecab
./configure --enable-utf8-only
# AppImage builds must not reuse objects compiled against another host's libc.
if [[ ${CLEAN_MECAB:-0} == 1 ]]; then
	make clean
fi
make -j8
popd
MECAB_DICT_INDEX="$BASEDIR/mecab/mecab/src/mecab-dict-index"

export LD_LIBRARY_PATH="$BASEDIR/mecab/mecab/src/.libs"

# UTF-8 の MeCab 辞書を組み立てる作業用ディレクトリ。

DICDIR=utf8dic

function reset_utf8_dic () {
	# 元の ipadic CSV ファイルを EUC-JP から UTF-8 に変換する。
	for file in mecab/mecab-ipadic/*.csv; do
		name=`basename $file`
		echo $name
		iconv -f EUC-jp -t UTF-8 $file -o ${DICDIR}/$name
	done
	#
	for file in mecab/mecab-ipadic/*.def; do
		name=`basename $file`
		echo $name
		iconv -f EUC-jp -t UTF-8 $file -o ${DICDIR}/$name
	done
}

# 元の辞書ファイルから作業用ディレクトリを作り直す。
rm -fr ${DICDIR}
mkdir ${DICDIR}
reset_utf8_dic

# ユーザ辞書を作業用ディレクトリにコピーする。
cp userdic/* utf8dic/

# MeCab の辞書ファイルを作業用ディレクトリにコピーする。
cp mecab/mecab-ipadic/dicrc ${DICDIR}/
#cp mecab/mecab-ipadic/*.def ${DICDIR}/
cp mecab/mecab-jumandic/model.def ${DICDIR}/
cp userdic/* ${DICDIR}/

# UTF-8 の MeCab バイナリ辞書を生成する。
pushd ${DICDIR}
"$MECAB_DICT_INDEX" -c UTF-8 -f UTF-8
popd

mkdir -p ${DICDIR}/reading
cp utf8dic/unk.dic utf8dic/char.bin utf8dic/matrix.bin ${DICDIR}/reading/
cp dicrc-reading ${DICDIR}/reading/dicrc
"$MECAB_DICT_INDEX" -d utf8dic -o ${DICDIR}/reading -s -c UTF-8 -f UTF-8 -F '%f[7]'

# 生成した辞書データを圧縮し、埋め込み用の C 配列へ変換する。

function my_xxd () {
	gzip -k ${DICDIR}/reading/$2 -c >/tmp/$1.gz
	zstd -19 ${DICDIR}/reading/$2 -f -o /tmp/$1.zst
#	perl my_xxd.pl -n xxd_$1_gz /tmp/$1.gz >gen/xxd_$1_gz.c
	perl my_xxd.pl -n xxd_$1_zst /tmp/$1.zst >gen/xxd_$1_zst.c
}

my_xxd dicrc dicrc
my_xxd unkdic unk.dic
my_xxd charbin char.bin
my_xxd sysdic sys.dic
my_xxd matrixbin matrix.bin

function make2 () {
	echo --- $1 $2
	rm -fr _build
	mkdir _build
	pushd _build
	${QMAKE} "CONFIG+=$2" ../$1.pro
	make -j10
	popd
}

if [ "${NO_DEBUG:=}" = "" ]; then
	make2 IncrementalSearchPlugin debug
fi
if [ "${NO_RELEASE:=}" = "" ]; then
	make2 IncrementalSearchPlugin release
fi

popd

