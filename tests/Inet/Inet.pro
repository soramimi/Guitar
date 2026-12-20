TARGET = InetProbe
CONFIG += console c++20
QT -= gui
QT += network
SRC = $$PWD/../../src
INCLUDEPATH += $$SRC $$SRC/common
SOURCES += probe.cpp \
    $$SRC/inet/inetclient.cpp \
    $$SRC/inet/inetresolver.cpp \
    $$SRC/inet/webclient.cpp
win32 {
    INCLUDEPATH += C:/vcpkg/installed/x64-windows/include
    LIBS += -LC:/vcpkg/installed/x64-windows/lib -llibssl -llibcrypto -lcrypt32 -lws2_32
} else {
    LIBS += -lssl -lcrypto
}

linux:QMAKE_LFLAGS += -Wl,--wrap=getaddrinfo,--wrap=connect,--wrap=poll
