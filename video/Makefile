# md-video player ROM (the encoder appends a clip to build/player.bin)
#   make            -> build/player.bin
CC      := m68k-elf-gcc
OBJCOPY := m68k-elf-objcopy
CFLAGS  := -m68000 -O2 -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns \
           -fomit-frame-pointer -Wall -Wno-pointer-sign -Isrc -Ibuild $(EXTRA)
LIBGCC  := $(shell $(CC) -m68000 -print-libgcc-file-name)
OBJS    := build/sega.o build/main.o build/pad.o build/util.o

all: build/player.bin

build:
	mkdir -p build

build/z80drv.bin build/z80syms.h: src/z80drv.asm tools/z80asm.py | build
	python3 tools/z80asm.py src/z80drv.asm build/z80drv.bin build/z80syms.h

build/sega.o: src/sega.s build/z80drv.bin | build
	cd src && $(CC) $(CFLAGS) -c sega.s -o ../build/sega.o

build/%.o: src/%.c src/*.h build/z80syms.h | build
	$(CC) $(CFLAGS) -c $< -o $@

# The player owns the first 64 KB; the clip header starts at 0x10000.
build/player.bin: $(OBJS) src/rom.ld
	$(CC) -m68000 -T src/rom.ld -nostdlib $(OBJS) $(LIBGCC) -o build/player.elf
	$(OBJCOPY) -O binary build/player.elf $@
	@python3 -c "import os,sys; n=os.path.getsize('$@'); print('player: %d bytes' % n); sys.exit(n > 0x10000)"

clean:
	rm -rf build/*.o build/*.elf build/player.bin build/z80drv.bin build/z80syms.h

.PHONY: all clean
