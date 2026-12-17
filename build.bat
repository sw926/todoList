@echo off
rem SimpleTodo - local Windows build. Needs MinGW-w64 on PATH (w64devkit, MSYS2,
rem or "choco install mingw").
rem
rem   build.bat          64-bit SimpleTodo.exe
rem   build.bat x86      32-bit SimpleTodo.exe (runs on 32- and 64-bit Windows)
rem
rem Keep this file ASCII-only: cmd.exe mis-parses UTF-8 text in batch files.
setlocal
cd /d "%~dp0"

set ARCH=amd64
if /i "%~1"=="x86" set ARCH=x86

where gcc >nul 2>nul || (echo [ERROR] gcc not found. Install MinGW-w64 and put its bin directory on PATH. & exit /b 1)
where windres >nul 2>nul || (echo [ERROR] windres not found. Install MinGW-w64 and put its bin directory on PATH. & exit /b 1)

rem Generate the manifest: the processor architecture must match the target
rem bitness, otherwise Windows refuses to start the exe ("side-by-side
rem configuration is incorrect"). Written without BOM.
powershell -NoProfile -Command "$s = (Get-Content -Raw src\app.manifest.in) -replace '@ARCH@', $env:ARCH; [IO.File]::WriteAllText((Join-Path (Get-Location) 'app.manifest'), $s, (New-Object Text.UTF8Encoding($false)))" || exit /b 1

windres -I . -O coff -o SimpleTodo.res.o src\res.rc || exit /b 1
gcc -O2 -Wall -Wextra -std=c11 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00 src\main.c src\store.c SimpleTodo.res.o -o SimpleTodo.exe -mwindows -municode -static -static-libgcc -s -lcomctl32 -lgdi32 -lshell32 -lole32 -luxtheme -luuid || exit /b 1
del SimpleTodo.res.o app.manifest
echo [OK] built SimpleTodo.exe (%ARCH%)
