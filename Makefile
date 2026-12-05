# SaveSync Retro - kompilacja krzyżowa (Linux -> Windows 95..Vista, 32-bit)
#   sudo apt-get install gcc-mingw-w64-i686
#   git clone https://www.bearssl.org/git/BearSSL bearssl
#   make
CROSS   ?= i686-w64-mingw32-
CC      := $(CROSS)gcc
WINDRES := $(CROSS)windres
BEAR    ?= bearssl
OUT     := SaveSyncRetro.exe

# BearSSL: bez źródeł losowości/czasu systemu (dostarcza je program) i bez instrukcji nowszych niż Pentium II
BR_DEFS := -DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 \
           -DBR_USE_GETENTROPY=0 -DBR_RDRAND=0 -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_POWER8=0 \
           -DBR_INT128=0 -DBR_UMUL128=0

CFLAGS  := -Os -march=i686 -mtune=pentium2 -mno-sse -mincoming-stack-boundary=2 \
           -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables \
           -fno-ident -Wall -Wno-unused-function -Wno-missing-braces \
           -DWINVER=0x0400 -D_WIN32_WINNT=0x0400 -D_WIN32_IE=0x0500 $(BR_DEFS) \
           -I$(BEAR)/inc -I$(BEAR)/src -Isrc

# PE dla Windows 4.0 (95/NT4): bez tego Windows 95 odmawia uruchomienia ("wymaga nowszej wersji Windows")
LDFLAGS := -nostdlib -mwindows -s \
           -Wl,--subsystem,windows:4.0 -Wl,--major-os-version,4 -Wl,--minor-os-version,0 \
           -Wl,--major-subsystem-version,4 -Wl,--minor-subsystem-version,0 \
           -Wl,-e,_WinMainCRTStartup -Wl,--disable-dynamicbase -Wl,--disable-nxcompat
LIBS    := -lkernel32 -luser32 -lgdi32 -lcomctl32 -lshell32 -ladvapi32 -lwsock32 -lgcc

APP_SRC  := src/crt0.c src/rt.c src/os_common.c src/os_win.c src/http.c src/config.c src/locator.c \
            src/tar.c src/drive.c src/engine.c src/ui.c
BEAR_SRC := $(wildcard $(BEAR)/src/*/*.c)
OBJ      := $(patsubst %.c,build/%.o,$(APP_SRC) $(BEAR_SRC)) build/app.res.o

all: $(OUT)

build/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

build/app.res.o: src/app.rc src/resource.h src/app.ico src/app.manifest
	@mkdir -p build
	$(WINDRES) -I src -O coff src/app.rc -o $@

$(OUT): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LIBS)
	@sh tools/check_imports.sh $@ $(CROSS)objdump

clean:
	rm -rf build $(OUT)

.PHONY: all clean
