DESTDIR = $$PWD/../_bin
TARGET = tooluse
STD_CPP = c++20
CONFIG += console $$STD_CPP
QT += core network

gcc:QMAKE_CXXFLAGS += -std=$$STD_CPP -Wall -Wextra -Werror=return-type -Werror=trigraphs -Wno-switch -Wno-reorder -Wno-unused-parameter -Wno-unused-parameter

BASEDIR = $$PWD/../../../
SRCDIR = $$BASEDIR/src
INCLUDEPATH += $$PWD/../../
INCLUDEPATH += $$BASEDIR/
INCLUDEPATH += $$SRCDIR
INCLUDEPATH += $$SRCDIR/common
INCLUDEPATH += $$SRCDIR/process/src/

DEFINES += NO_LOGGER
DEFINES += NO_TRACELOG

msvc:INCLUDEPATH += C:/vcpkg/installed/x64-windows/include
msvc:LIBS += -LC:/vcpkg/installed/x64-windows/lib

# msvc:LIBS += -lws2_32

LIBS += -lssl -lcrypto

msvc {
    LIBS += -lzlib -lole32 -lshell32
}

!msvc {
    LIBS += -lz
}

!msvc:LIBS += -lcurl
msvc:LIBS += -llibcurl

# include($$BASEDIR/../libfiletype.pri)

SRC = $$PWD/../../../src

SOURCES += \
	$$SRC/process/src/AbstractProcess.cpp \
	$$SRC/ai/AiApiBridge.cpp \
	$$SRC/Logger.cpp \
	$$SRC/MyProcess.cpp \
	$$SRC/ai/GenerativeAI.cpp \
	$$SRC/common/misc.cpp \
	$$SRC/common/q/Dir.cpp \
	$$SRC/common/q/FileInfo.cpp \
	$$SRC/common/realpath.cpp \
	$$SRC/common/unicode_conversion.cpp \
	$$SRC/common/urlencode.cpp \
	$$SRC/inet/curlclient.cpp \
	$$SRC/inet/inetclient.cpp \
	$$SRC/inet/inetresolver.cpp \
	$$SRC/inet/webclient.cpp \
	../../../src/inet/httpstatus.cpp \
	../../../src/process/src/ProcessHelper.cpp \
	../../common/ConfigParser.cpp \
	../../common/LineReader.cpp \
	../../common/chatutil.cpp \
	../../common/rwfile.cpp \
	../src/main.cpp

HEADERS +=  \
	$$SRC/AbstractProcess.h \
	$$SRC/ai/AiApiBridge.h \
	$$SRC/Logger.h \
	$$SRC/MyProcess.h \
	$$SRC/ai/GenerativeAI.h \
	$$SRC/common/base64.h \
	$$SRC/common/joinpath.h \
	$$SRC/common/jstream.h \
	$$SRC/common/misc.h \
	$$SRC/common/q/Dir.h \
	$$SRC/common/q/FileInfo.h \
	$$SRC/common/realpath.h \
	$$SRC/common/unicode_conversion.h \
	$$SRC/common/urlencode.h \
	$$SRC/inet/curlclient.h \
	$$SRC/inet/inetclient.h \
	$$SRC/inet/inetresolver.h \
	$$SRC/inet/webclient.h \
	../../../src/inet/httpstatus.h \
	../../../src/process/src/AbstractProcess.h \
	../../../src/process/src/CommandLine.h \
	../../../src/process/src/ConPtyWorkerProtocol.h \
	../../../src/process/src/ProcessHelper.h \
	../../common/ConfigParser.h \
	../../common/LineReader.h \
	../../common/chatutil.h \
	../../common/rwfile.h

msvc {
SOURCES += \
	$$SRC/common/wstring.cpp \
	../../../src/process/src/BasicProcessWin.cpp \
	../../../src/process/src/BasicProcessWinConPty.cpp \
	../../../src/process/src/ProcessWin.cpp \
	../../../src/process/src/ProcessWinConPty.cpp \
	../../../src/process/src/ProcessWinConPtyWithWorker.cpp \
	../../../src/process/src/ProcessWinPty.cpp
HEADERS +=  \
	$$SRC/common/wstring.h \
	../../../src/process/src/BasicProcessWin.h \
	../../../src/process/src/BasicProcessWinConPty.h \
	../../../src/process/src/ProcessWin.h \
	../../../src/process/src/ProcessWinConPty.h \
	../../../src/process/src/ProcessWinConPtyWithWorker.h \
	../../../src/process/src/ProcessWinHelper.h \
	../../../src/process/src/ProcessWinPty.h
}

!msvc {
	SOURCES += \
		../../../src/process/src/BasicProcessPosix.cpp
	HEADERS += \
		../../../src/process/src/BasicProcessPosix.h
}

