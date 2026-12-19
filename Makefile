# Visual Menu for the Mega EverDrive Pro
#   make            -> build/vmenu.md       (runs on the cart, reads the SD card)
#   make demo       -> build/vmenu-demo.md  (built-in sample games, for emulators)

CC      := m68k-elf-gcc
OBJCOPY := m68k-elf-objcopy
CFLAGS  := -m68000 -O2 -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-toplevel-reorder -fno-reorder-functions \
           -fomit-frame-pointer -Wall -Wno-pointer-sign -Wno-unused-parameter -Isrc $(EXTRA)
LIBGCC  := $(shell $(CC) -m68000 -print-libgcc-file-name)

COMMON  := src/sega.s src/main.c src/retro.c src/th_blackbox.c src/juke.c src/pattern.c src/vdp.c src/pad.c src/util.c src/text.c src/spr.c src/fonts.c src/th_broadcast.c src/theme_common.c src/list.c src/attract.c src/th_shapes.c src/th_sticker.c src/theme_gfx.c src/fmplay.c src/fm_data.c src/resume.c
CART    := $(COMMON) src/fs_cart.c src/launch.c src/everdrive.c src/dbg.c src/fm_kit.s src/intro_gfx.c
DEMO    := $(COMMON) src/fs_demo.c src/demo_data.c src/fm_kit.s src/intro_gfx.c

all: build/vmenu.md
demo: build/vmenu-demo.md

build/%.o: src/%.c src/*.h | build
	$(CC) $(CFLAGS) -c $< -o $@

build/fs_demo.o: src/fs_demo.c src/*.h FORCE | build
	$(CC) $(CFLAGS) -DAUTOPILOT='"$(AUTO)"' -DDEMO_THEME=$(or $(THEME),0xFF) -c $< -o $@

FORCE:

src/fonts.c: tools/mkfonts.py
	python3 tools/mkfonts.py $@

src/theme_gfx.c: tools/mkthemes.py
	python3 tools/mkthemes.py $@

build/sega.o: src/sega.s src/font.bin | build
	cd src && $(CC) $(CFLAGS) -c sega.s -o ../build/sega.o

# the FM songs' drum kit (Z80 DAC) and the player's tables, from md-music / md-chip (tools/mkfms.py)
build/fm_kit.o: src/fm_kit.s assets/fm/samples.bin | build
	cd src && $(CC) $(CFLAGS) -c fm_kit.s -o ../build/fm_kit.o

# boot intro art (the user's Mega Drive logos), linked after the kit
src/intro_gfx.c: tools/intro_art.py assets/intro/md_mark.webp assets/intro/md_square.png
	python3 tools/intro_art.py $@

src/fm_data.c: assets/fm/samples.json tools/mkfms.py
	python3 tools/mkfms.py --tables $@

objs = $(patsubst src/%,build/%,$(patsubst %.s,%.o,$(patsubst %.c,%.o,$(1))))

build/vmenu.md: $(call objs,$(CART)) src/rom.ld
	$(CC) -m68000 -T src/rom.ld -nostdlib $(call objs,$(CART)) $(LIBGCC) -o build/vmenu.elf
	$(OBJCOPY) --pad-to 0x40000 -O binary build/vmenu.elf $@
	@python3 -c "import os,sys; n=os.path.getsize('$@'); sys.exit('$@ is %d bytes: over the 256 KB cart menu' % n if n > 0x40000 else 0)"
	python3 tools/fixsum.py $@

build/vmenu-demo.md: $(call objs,$(DEMO)) src/rom.ld
	$(CC) -m68000 -T src/rom.ld -nostdlib $(call objs,$(DEMO)) $(LIBGCC) -o build/vmenu-demo.elf
	$(OBJCOPY) --pad-to 0x40000 -O binary build/vmenu-demo.elf $@
	python3 -c "f=open('$@','r+b');f.seek(0x100);f.write(b'SEGA MEGA DRIVE ')"
	python3 tools/fixsum.py $@

src/demo_data.c: demo/tree.txt tools/mkdemo.py tools/mkindex.py demo/VMENU/box $(wildcard assets/preview/*.VMA) $(wildcard assets/demo_music/*)
	python3 tools/mkdemo.py demo/tree.txt demo/VMENU $@

build:
	mkdir -p build

clean:
	rm -rf build src/demo_data.c

.PHONY: all demo clean
