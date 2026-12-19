# Mega Drive Visual Menu

A box-art menu for the **Mega EverDrive Pro** that runs on the Mega Drive / Genesis itself.
It replaces the cart's file list with box art, illustrations and game details for every game,
four themes (Mega Drive JP, Broadcast, Shapes, Sticker), Surprise me and smart lists,
a screensaver, and a jukebox for songs arranged for the console's FM chip.

More, with video: https://www.mitchellv.me/work/mega-drive-menu

## Install (no building needed)

Download the latest release, then follow its README. In short, with the SD card in your computer:

```
python3 vmenu_setup.py install /Volumes/YOURCARD
```

The setup tool backs up the card's `MEGA` folder first, keeps Krikzz's menu as `MEGA/krikzz-os.dat`
(the Visual Menu still starts games through it, and `uninstall` puts it back), and downloads box art
and game details on your own computer. No games, art or Krikzz software ship with this project.

## Your own music and videos

The setup tool also puts your own songs and videos on the card, converted for the console:

```
python3 vmenu_setup.py music /Volumes/YOURCARD "Some Song.mp3" "An Album Folder"   # recordings
python3 vmenu_setup.py music /Volumes/YOURCARD "Song.mid"                         # arranged for the FM chip
python3 vmenu_setup.py video /Volumes/YOURCARD "My Clip.mp4" --title "My Clip"     # streams from the card
```

Covers, titles and artists come from the files' tags. Videos get their menu pictures from a frame.
Both need ffmpeg. The release's README has the details, options and limits.

## Build

Needs `m68k-elf-gcc` / `m68k-elf-objcopy` and Python 3 with Pillow and NumPy.

```
make                               # build/vmenu.md: the menu for the cart (MEGA/megaos.dat)
make demo                          # build/vmenu-demo.md: emulator build with built-in sample games
python3 tools/mkrelease.py VERSION # dist/VisualMenu-VERSION.zip (builds the video player too)
```

`make demo` embeds art for the games in `demo/tree.txt` from `demo/VMENU/`, which isn't in the repo
(it's game art). Fill it with `tools/fetch_art.py` and `tools/theme_art.py`, or use your own.

Layout:

- `src/` the menu (68000 C + asm). `fs_cart.c` talks to the cart, `fs_demo.c` fakes it for emulators.
- `tools/` art, index and release tools (Python), plus USB tools for a cart on the cable
  (`install_menu.py`, `shot.py`, `usbpad.py`).
- `release/` the setup tool and the README that ship in the release zip.
- `music/` the FM song language, compiler and instruments, and the MIDI arranger (see `music/README.md`).
- `video/` the streaming video player (68000 C + Z80) and its encoder (see `video/README.md`).
- `vendor/` Krikzz's Mega EverDrive Pro library (MIT, see `vendor/LICENSE`).

The resume-by-picture screen for save states (`src/resume.c`) is unfinished on real hardware and
off by default; build it with `make EXTRA=-DRESUME_PICKER`.

## License

Free for personal, non-commercial use under the PolyForm Noncommercial License 1.0.0 (`LICENSE`).
For any commercial use, including selling it on or with carts, ask first.
Krikzz's files in `vendor/` and `src/everdrive.*` keep their MIT license.
"Mega Drive", "Genesis" and "SEGA" are trademarks of SEGA; this project isn't affiliated with SEGA or Krikzz.
