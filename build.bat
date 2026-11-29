@echo off
rem Builds MoonbazaLauncher.exe with the gcc bundled in the raylib Windows installer.
rem Usage:  build.bat          release build (no console window)
rem         build.bat debug    debug build (console window with logs)
setlocal

if "%RAYLIB_PATH%"=="" set "RAYLIB_PATH=C:\raylib"
set "PATH=%RAYLIB_PATH%\w64devkit\bin;%PATH%"

where gcc >nul 2>nul
if errorlevel 1 (
    echo [error] gcc not found. Install raylib for Windows ^(https://raysan5.itch.io/raylib^) or set RAYLIB_PATH.
    exit /b 1
)

set "SRC=src\main.c src\pixelfont.c src\launcher.c src\server.c src\net.c src\platform.c"
set "INC=-Isrc -I"%RAYLIB_PATH%\raylib\src""
set "LIBS=-L"%RAYLIB_PATH%\raylib\src" -lraylib -lopengl32 -lgdi32 -lwinmm -lwinhttp -lshell32 -lcrypt32"

if /i "%1"=="debug" (
    set "FLAGS=-g -O0 -std=gnu11 -Wall -Wextra"
    set "SUBSYS="
) else (
    set "FLAGS=-O2 -std=gnu11 -Wall -Wextra -s"
    set "SUBSYS=-mwindows"
)

if not exist build mkdir build
echo Embedding assets ...
windres -I assets -i assets\resources.rc -O coff -o build\resources.o
if errorlevel 1 (
    echo [error] windres failed.
    exit /b 1
)
echo Building build\MoonbazaLauncher.exe ...
gcc %FLAGS% %INC% %SRC% build\resources.o -o build\MoonbazaLauncher.exe %LIBS% -static %SUBSYS%
if errorlevel 1 (
    echo [error] Build failed.
    exit /b 1
)
echo Done: build\MoonbazaLauncher.exe
