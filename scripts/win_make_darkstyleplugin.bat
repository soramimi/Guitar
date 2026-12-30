@echo off
setlocal
set "PROJECT=%~dp0..\subprojects\QtDarkStyle"
if not defined QMAKE set "QMAKE=qmake"
if not defined JOM set "JOM=jom"
if not defined LIBDIR set "LIBDIR=%~dp0..\lib"
if not defined BINDIR set "BINDIR=%~dp0..\_bin"
if defined VCVARS_BAT call "%VCVARS_BAT%"
if not "%errorlevel%"=="0" exit /b %errorlevel%

if not exist "%LIBDIR%\soramimi.jp" mkdir "%LIBDIR%\soramimi.jp" || exit /b 1
if not exist "%BINDIR%" mkdir "%BINDIR%" || exit /b 1
if not exist "%PROJECT%\build\guitar" mkdir "%PROJECT%\build\guitar" || exit /b 1
cd /d "%PROJECT%\build\guitar" || exit /b 1
"%QMAKE%" "%PROJECT%\DarkStylePlugin.pro" "CONFIG+=debug_and_release"
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_DEBUG call :build debug darkstyleplugind.dll
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_RELEASE call :build release darkstyleplugin.dll
exit /b %errorlevel%

:build
"%JOM%" %1
if not "%errorlevel%"=="0" exit /b %errorlevel%
copy /Y "%PROJECT%\_bin\%2" "%LIBDIR%\soramimi.jp\%2" || exit /b 1
copy /Y "%PROJECT%\_bin\%2" "%BINDIR%\%2" || exit /b 1
exit /b 0
