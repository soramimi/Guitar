main:

clean:
	cd /Guitar && rm -fr _bin _build

build-all: clean filetypeplugin incrementalsearchplugin
	cd /Guitar && QMAKE=qmake6 ruby scripts/make_all.rb

build-all5: clean filetypeplugin5 incrementalsearchplugin5
	cd /Guitar && QMAKE=qmake ruby scripts/make_all.rb

build: clean filetypeplugin incrementalsearchplugin darkstyleplugin
	cd /Guitar ; ruby prepare.rb
	mkdir /Guitar/_build && cd /Guitar/_build && qmake6 "CONFIG+=release" /Guitar/Guitar.pro && make -j8

build5: clean filetypeplugin5 incrementalsearchplugin5 darkstyleplugin5
	cd /Guitar ; ruby prepare.rb
	mkdir /Guitar/_build && cd /Guitar/_build && qmake "CONFIG+=release" /Guitar/Guitar.pro && make -j8

filetypeplugin:
	cd /Guitar/subprojects/FileTypePlugin/ && bash build-gcc.sh

filetypeplugin5:
	cd /Guitar/subprojects/FileTypePlugin/ && QMAKE=qmake bash build-gcc.sh

incrementalsearchplugin:
	cd /Guitar/subprojects/IncrementalSearchPlugin/ && bash build-gcc.sh

incrementalsearchplugin5:
	cd /Guitar/subprojects/IncrementalSearchPlugin/ && QMAKE=qmake bash build-gcc.sh

darkstyleplugin:
	bash /Guitar/scripts/gcc_make_darkstyleplugin.sh

darkstyleplugin5:
	QMAKE=qmake bash /Guitar/scripts/gcc_make_darkstyleplugin.sh

deb: build
	cd /Guitar/packaging/deb && ruby mk-deb.rb

appimage: build
	bash make-appimage.sh

doxy:
	cd /Guitar/doxy ; make clean ; make

migemo:
	cd /Guitar/cmigemo ; ./configure
	cd /Guitar/cmigemo ; make gcc
	cd /Guitar/cmigemo/dict ; make utf-8

