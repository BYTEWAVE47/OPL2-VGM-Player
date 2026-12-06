@echo off
setlocal
cd /d "%~dp0"

rem Build the YM3812 VGM player with MinGW-w64 (gcc + windres on PATH).
rem Usage:
rem   build.bat          release build -> vgm_player.exe
rem   build.bat debug    debug build   -> build\vgm_player_debug.exe

where gcc >nul 2>nul
if errorlevel 1 (
    echo [error] gcc was not found in PATH.
    echo         Install MSYS2/MinGW-w64 and add its bin directory to PATH.
    exit /b 1
)
where windres >nul 2>nul
if errorlevel 1 (
    echo [error] windres was not found in PATH.
    exit /b 1
)

if not exist build mkdir build

echo [1/2] compiling resources...
windres -I src src\app.rc -O coff -o build\app.res
if errorlevel 1 (
    echo [error] windres failed.
    exit /b 1
)

set SOURCES=src\main.c src\vgm.c src\util.c src\ym3812.c src\audio.c third_party\miniz_tinfl.c
set LIBS=-lcomdlg32 -lcomctl32 -lshell32 -lole32 -loleaut32 -luuid -lwinmm -lgdi32 -luser32

if /i "%~1"=="debug" goto debug

echo [2/2] linking vgm_player.exe...
gcc -std=c99 -O2 -s -Wall -Wextra -mwindows -finput-charset=UTF-8 -static ^
    -I src -I third_party %SOURCES% build\app.res ^
    -o vgm_player.exe %LIBS%
if errorlevel 1 (
    echo [error] gcc failed.
    exit /b 1
)
echo done: vgm_player.exe
exit /b 0

:debug
echo [2/2] linking build\vgm_player_debug.exe...
gcc -std=c99 -O1 -g -Wall -Wextra -mwindows -finput-charset=UTF-8 ^
    -I src -I third_party %SOURCES% build\app.res ^
    -o build\vgm_player_debug.exe %LIBS%
if errorlevel 1 (
    echo [error] gcc failed.
    exit /b 1
)
echo done: build\vgm_player_debug.exe
exit /b 0
