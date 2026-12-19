# Visual Menu for the Mega EverDrive Pro

A new menu for the Mega EverDrive Pro: box art and gameplay for every game, four themes,
Surprise me and other smart rows, a Continue row, a screensaver and a jukebox. It runs on the Mega Drive / Genesis itself.

More about it: https://www.mitchellv.me/work/mega-drive-menu
Source code: https://github.com/hotdog-face/mega-drive-visual-menu

## What you need

- A **Mega EverDrive Pro** with its SD card set up as usual (the `MEGA` folder from Krikzz's
  OS download on it). Other EverDrives (X3, X5, X7) won't work.
- A computer (Mac, Windows or Linux) with **Python 3.9 or newer**, and two Python packages:

      python3 -m pip install pillow numpy

  (On Windows, use `py` instead of `python3`.)
- An internet connection the first time, to download box art and game details.

## Install

1. Put the EverDrive's SD card in your computer.
2. Open a terminal in this folder and run, with your card's location:

       python3 vmenu_setup.py install /Volumes/YOURCARD      (Mac)
       py vmenu_setup.py install E:\                           (Windows)
       python3 vmenu_setup.py install /media/you/YOURCARD    (Linux)

   The first run downloads art for every game on the card, so it takes a while. Later runs
   reuse what they downloaded.
3. Eject the card safely, put it in the cart and turn the console on.

What it does to the card:
- Copies your card's `MEGA` folder to `backups/` here first.
- Keeps Krikzz's menu as `MEGA/krikzz-os.dat` (the Visual Menu uses it to start some games)
  and puts the Visual Menu in its place as `MEGA/megaos.dat`.
- Writes art and lists to a new `VMENU` folder.

**It never moves, renames or deletes your games or saves.**

## Added or removed games?

    python3 vmenu_setup.py update /Volumes/YOURCARD

## Using it

- **D-pad** to move, **A** to open or play, **B** to go back, **C** to favorite, **START** for options
  (theme, screensaver, intro and sounds).
- **In a game: START + A** saves a state, **START + B** loads it, **START + DOWN** opens the
  EverDrive's in-game menu.

Some games start through Krikzz's menu instead (Sega CD, 32X, Master System, NES, very large
ROMs and a few listed in `VMENU/USEOS.TXT`). They work the same; only the loading looks different.

## Uninstall

    python3 vmenu_setup.py uninstall /Volumes/YOURCARD

This puts Krikzz's menu back as the card's menu. The `VMENU` folder can then be deleted.

If you update the EverDrive's OS from Krikzz's site, his update replaces the menu file: run
`install` again afterwards.

## Where the art comes from

Box art, title screens and gameplay shots come from the
[libretro-thumbnails](https://github.com/libretro-thumbnails) project. Years, developers, player
counts and ratings come from the [LaunchBox games database](https://gamesdb.launchbox-app.com).
Both are downloaded on your computer by the setup tool. None of them are included in this download,
and neither are games or Krikzz's OS files.

## Not included (yet)

The Jukebox and video player work with music and video converted for the console. The tools for
converting your own files aren't part of this release.

## License

Free for personal, non-commercial use under the PolyForm Noncommercial License 1.0.0 (LICENSE.md).
For commercial use, including selling it on or with carts, ask first.
"Mega Drive", "Genesis" and "SEGA" are trademarks of SEGA. This project isn't affiliated with SEGA or Krikzz.
