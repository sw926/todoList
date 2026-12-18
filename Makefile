# SimpleTodo — 用 mingw-w64 构建 Windows exe
#
#   make                        交叉编译 SimpleTodo.exe（自动探测 x86_64-w64-mingw32- 前缀）
#   make OUT=dist/x86/SimpleTodo.exe ARCH=x86 CROSS=i686-w64-mingw32-
#                               32 位版本（32 / 64 位 Windows 都能运行）
#   make test                   数据层单元测试（原生 cc）
#   make clean
#
# ARCH 是写进两份清单的处理器架构（amd64 / x86），必须与目标位数一致。

ifeq ($(origin CROSS),undefined)
CROSS := $(shell command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 && echo x86_64-w64-mingw32-)
endif

OUT     ?= SimpleTodo.exe
ARCH    ?= amd64
OUTDIR  := $(patsubst %/,%,$(dir $(OUT)))
CC      := $(CROSS)gcc
WINDRES := $(CROSS)windres
CFLAGS  := -O2 -Wall -Wextra -std=c11 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -D_WIN32_IE=0x0A00
LIBS    := -lgdi32 -lshell32 -lole32 -luxtheme -luuid
LDFLAGS := -mwindows -municode -static -static-libgcc -s

RES := $(OUT:.exe=.res.o)
MANS := $(OUTDIR)/app.manifest $(OUTDIR)/comctl6.manifest

.PHONY: all test clean

all: $(OUT)

# 清单模板里的 @ARCH@ 按目标架构替换
$(OUTDIR)/%.manifest: src/%.manifest.in
	@mkdir -p $(OUTDIR)
	sed -e 's/@ARCH@/$(ARCH)/' $< > $@

$(RES): src/res.rc src/resource.h src/resdefs.h $(MANS) assets/icon.ico
	@mkdir -p $(OUTDIR)
	$(WINDRES) -I $(OUTDIR) -O coff -o $@ src/res.rc

$(OUT): src/main.c src/store.c src/store.h $(RES)
	$(CC) $(CFLAGS) src/main.c src/store.c $(RES) -o $@ $(LDFLAGS) $(LIBS)

test: build/test_store
	./build/test_store

build/test_store: tests/test_store.c src/store.c src/store.h
	@mkdir -p build
	cc -Isrc -std=c11 -Wall -Wextra tests/test_store.c src/store.c -o $@

clean:
	rm -rf build dist SimpleTodo.exe SimpleTodo.res.o app.manifest comctl6.manifest res.o
