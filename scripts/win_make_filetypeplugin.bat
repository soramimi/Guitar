@echo off
rem Build script for the FileTypePlugin subproject on Windows using MSVC and JOM.
rem Builds libfile, liboniguruma, and FileTypePlugin in both debug and release
rem configurations unless NO_DEBUG=1 or NO_RELEASE=1 is set.
rem
rem Environment variables (all optional -- defaults shown below):
rem   QMAKE       Path to qmake.exe
rem   JOM         Path to jom.exe (parallel nmake replacement)
rem   VCVARS_BAT  Path to vcvars64.bat (MSVC environment setup script)
rem   NO_DEBUG    Set to any non-empty value to skip the debug build
rem   NO_RELEASE  Set to any non-empty value to skip the release build

setlocal
set "DIR=%~dp0..\subprojects\FileTypePlugin"
set "BUILDDIR=%DIR%\_build"
cd /d "%DIR%" || exit /b 1

rem Use default Qt/MSVC paths if the environment variables are not set.
if "%QMAKE%"=="" (
  set "QMAKE=C:\Qt\6.11.0\msvc2022_64\bin\qmake.exe"
)

if "%JOM%"=="" (
  set "JOM=C:\Qt\Tools\QtCreator\bin\jom\jom.exe"
)

if "%VCVARS_BAT%"=="" (
  set "VCVARS_BAT=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
)

rem Initialize the MSVC build environment.
call "%VCVARS_BAT%"
if not "%errorlevel%"=="0" exit /b %errorlevel%

rem Build debug configurations unless NO_DEBUG is set.
if not defined NO_DEBUG call :MAKE libfile debug
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_DEBUG call :MAKE liboniguruma debug
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_DEBUG call :MAKE FileTypePlugin debug
if not "%errorlevel%"=="0" exit /b %errorlevel%

rem Build release configurations unless NO_RELEASE is set.
if not defined NO_RELEASE call :MAKE libfile release
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_RELEASE call :MAKE liboniguruma release
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not defined NO_RELEASE call :MAKE FileTypePlugin release
if not "%errorlevel%"=="0" exit /b %errorlevel%

exit /b 0

rem Subroutine: clean the build directory, run qmake for the given project and
rem configuration, then build with JOM.
rem   %1 = project name (e.g. FileTypePlugin)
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
