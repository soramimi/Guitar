@echo off
rem Build script for the main Guitar application on Windows using MSVC and JOM.
rem Builds Guitar in debug and/or release configurations, then runs windeployqt
rem to collect Qt runtime DLLs and copies additional DLLs from the lib directory.
rem
rem Environment variables (all optional — defaults shown below):
rem   BINDIR       Output directory for built executables (default: project\_bin\)
rem   QMAKE        Path to qmake.exe
rem   JOM          Path to jom.exe (parallel nmake replacement)
rem   VCVARS_BAT   Path to vcvars64.bat (MSVC environment setup script)
rem   WINDEPLOYQT  Path to windeployqt.exe
rem   NO_DEBUG     Set to any non-empty value to skip the debug build
rem   NO_RELEASE   Set to any non-empty value to skip the release build

setlocal
set "DIR=%~dp0.."
set "BUILDDIR=%DIR%\_build"
cd /d "%DIR%" || exit /b 1

rem Use default output paths if not provided by the caller.
if "%BINDIR%"=="" (
  set "BINDIR=%DIR%\_bin"
)

if "%LIBDIR%"=="" (
  set "LIBDIR=%DIR%\lib"
)

rem Use default Qt/MSVC paths if the environment variables are not set.
if "%QMAKE%"=="" (
  set "QMAKE=C:\Qt\6.11.0\msvc2022_64\bin\qmake.exe"
)

if "%JOM%"=="" (
  set "JOM=C:\Qt\Tools\QtCreator\bin\jom\jom.exe"
)

if "%WINDEPLOYQT%"=="" (
  set "WINDEPLOYQT=C:\Qt\6.11.0\msvc2022_64\bin\windeployqt.exe"
)

if "%VCVARS_BAT%"=="" (
  set "VCVARS_BAT=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
)

rem Initialize the MSVC build environment.
call "%VCVARS_BAT%"
if not "%errorlevel%"=="0" exit /b %errorlevel%

rem Build the debug configuration unless NO_DEBUG is set.
if not defined NO_DEBUG call :MAKE Guitar debug
if not "%errorlevel%"=="0" exit /b %errorlevel%

rem Build the release configuration unless NO_RELEASE is set.
if not defined NO_RELEASE call :MAKE Guitar release
if not "%errorlevel%"=="0" exit /b %errorlevel%

rem Extract bundled Windows helper tools (e.g. credential helpers) into BINDIR.
7z x -y "-o%BUILDDIR%" "%DIR%\misc\win32tools.zip"
if not "%errorlevel%"=="0" exit /b %errorlevel%
copy /Y "%BUILDDIR%\win32tools\*" "%BINDIR%\"
if not "%errorlevel%"=="0" exit /b %errorlevel%

rem Run windeployqt to copy the required Qt runtime DLLs alongside each executable.
if not defined NO_DEBUG "%WINDEPLOYQT%" "%BINDIR%\Guitard.exe"
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_RELEASE "%WINDEPLOYQT%" "%BINDIR%\Guitar.exe"
if not "%errorlevel%"=="0" exit /b %errorlevel%

exit /b 0

rem Subroutine: clean the build directory, run qmake for the given project and
rem configuration, then build with JOM.
rem   %1 = project name (e.g. Guitar)
rem   %2 = configuration (debug or release)
:MAKE
echo Building %1 (%2)
if exist "%BUILDDIR%" rmdir /s /q "%BUILDDIR%"
if exist "%BUILDDIR%" exit /b 1
mkdir "%BUILDDIR%" || exit /b 1
cd /d "%BUILDDIR%" || exit /b 1
"%QMAKE%" "CONFIG+=%2" "../%1.pro"
if not "%errorlevel%"=="0" exit /b %errorlevel%
"%JOM%"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cd /d "%DIR%" || exit /b 1
exit /b 0
