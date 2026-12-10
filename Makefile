# SimpleTodo — mingw-w64 交叉编译（macOS/Linux 上编译 Windows exe）
#   make          编译 SimpleTodo.exe
#   make test     运行数据层单元测试（原生 cc）
#   make clean

# 自动探测交叉编译前缀：macOS/Linux 上用 mingw-w64 交叉编译，
# Windows MSYS2 原生环境可用 `make CROSS=`（显式传空则用原生 gcc/windres）
ifeq ($(origin CROSS),undefined)
CROSS := $(shell command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 && echo x86_64-w64-mingw32-)
endif
CC      := $(CROSS)gcc
WINDRES := $(CROSS)windres
CFLAGS  := -O2 -Wall -Wextra -std=c11 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00
LIBS    := -lcomctl32 -lgdi32 -lshell32 -lole32 -luuid
LDFLAGS := -mwindows -municode -static -static-libgcc -s

.PHONY: all clean test

all: SimpleTodo.exe

res.o: src/res.rc src/app.manifest assets/icon.ico
	$(WINDRES) -O coff -o $@ $<

SimpleTodo.exe: src/main.c src/store.c res.o
	$(CC) $(CFLAGS) src/main.c src/store.c res.o -o $@ $(LDFLAGS) $(LIBS)

test: build/test_store
	./build/test_store

build/test_store: tests/test_store.c src/store.c src/store.h
	@mkdir -p build
	cc -Isrc -std=c11 -Wall -Wextra tests/test_store.c src/store.c -o $@

clean:
	rm -f res.o SimpleTodo.exe build/test_store
