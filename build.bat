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

rem Generate the two manifests from their templates (the processor architecture
rem must match the target bitness). Written without BOM.
powershell -NoProfile -Command "$enc = New-Object Text.UTF8Encoding($false); foreach ($n in 'app','comctl6') { $s = (Get-Content -Raw ('src\' + $n + '.manifest.in')) -replace '@ARCH@', $env:ARCH; [IO.File]::WriteAllText((Join-Path (Get-Location) ($n + '.manifest')), $s, $enc) }" || exit /b 1

windres -I . -O coff -o SimpleTodo.res.o src\res.rc || exit /b 1
gcc -O2 -Wall -Wextra -std=c11 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00 src\main.c src\store.c SimpleTodo.res.o -o SimpleTodo.exe -mwindows -municode -static -static-libgcc -s -lgdi32 -lshell32 -lole32 -luxtheme -luuid || exit /b 1
del SimpleTodo.res.o app.manifest comctl6.manifest
echo [OK] built SimpleTodo.exe (%ARCH%)
