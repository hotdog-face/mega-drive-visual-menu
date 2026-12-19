# Mega Drive Visual Menu

A box-art menu for the **Mega EverDrive Pro** that runs on the Mega Drive / Genesis itself.
It replaces the cart's file list with box art, illustrations and game details for every game,
four themes (Mega Drive JP, Broadcast, Shapes, Sticker), Surprise me and smart lists,
a screensaver, a jukebox, and video that streams from the SD card.

![The Visual Menu on a Mega EverDrive Pro: box art, the screensaver, four themes, save pictures, the jukebox and video](docs/hero.gif)

More, with video: https://www.mitchellv.me/work/mega-drive-menu

## What it looks like

**Box art for every game.** The cover changes as you move, with the publisher and year. C marks a favorite.

![Browsing the Platformers folder in the Mega Drive JP theme](docs/browse.gif)

**Full-screen illustrations** for the screensaver, baked to fit the console's tiles and colors.

![Twelve of the screensaver illustrations as the console shows them](docs/illustrations.png)

**Four themes.** Mega Drive JP above, plus Broadcast, Shapes and Sticker.

![The Broadcast, Shapes and Sticker themes](docs/themes.png)

**Surprise me** spins through the library and lands on something to play.

![Surprise me landing on Shinobi III](docs/surprise.gif)

**Save states you pick by picture** (coming in the next release). The menu draws each save's screen from the save file.

![The Resume screen: three saves wipe in, then the New Game card](docs/resume.gif)

**A jukebox** for recordings and songs arranged for the FM chip, with album art.

![The Jukebox playing a song with its cover and a level meter](docs/jukebox.gif)

**Video that streams from the SD card**, with sound, pause and seeking.

![Sonic Mania's opening playing on the Mega Drive](docs/video.gif)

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
