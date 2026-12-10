@echo off
chcp 65001 >nul
rem SimpleTodo — Windows 本地构建（需要 MinGW-w64：MSYS2 或 w64devkit）
cd /d "%~dp0"

where gcc >nul 2>nul || (echo [错误] 未找到 gcc，请安装 MinGW-w64 & exit /b 1)
where windres >nul 2>nul || (echo [错误] 未找到 windres，请安装 MinGW-w64 & exit /b 1)

windres -O coff -o res.o src\res.rc || exit /b 1
gcc -O2 -Wall -Wextra -std=c11 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00 ^
  src\main.c src\store.c res.o ^
  -o SimpleTodo.exe -mwindows -municode -static -static-libgcc -s ^
  -lcomctl32 -lgdi32 -lshell32 -lole32 -luuid || (del res.o & exit /b 1)
del res.o
echo [完成] 已生成 SimpleTodo.exe
