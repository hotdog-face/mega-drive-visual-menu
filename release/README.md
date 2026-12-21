# Visual Menu for the Mega EverDrive Pro

A new menu for the Mega EverDrive Pro: box art and gameplay for every game, four themes,
Surprise me and other smart rows, a Continue row, a screensaver, a jukebox and a video player. It runs on the Mega Drive / Genesis itself.

More about it: https://www.mitchellv.me/work/mega-drive-menu
Source code: https://github.com/hotdog-face/mega-drive-visual-menu

## What you need

- A **Mega EverDrive Pro** with its SD card set up as usual (the `MEGA` folder from Krikzz's
  OS download on it). Other EverDrives (X3, X5, X7) won't work.
- A computer (Mac, Windows or Linux) with **Python 3.9 or newer**. The box art also needs two
  Python packages, Pillow and NumPy: if they're missing, the setup offers to install them for you
  (into `work/pyenv` next to it, nothing else changes). Or install them yourself first:

      python3 -m pip install pillow numpy

  (On Windows, use `py` instead of `python3`.) Without them games still start, just without art.
- An internet connection the first time, to download box art and game details.
- For your own music and videos: **ffmpeg** (see below).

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

## Add your own music

The Jukebox row appears in the library once the card has at least one song. Two kinds of song:

**Recordings** (MP3, FLAC, M4A, WAV, OGG...) play as 8-bit samples through the console's sound chip.
That's lo-fi but recognisable, and about 1 MB of card space a minute.

    python3 vmenu_setup.py music /Volumes/YOURCARD "Some Song.mp3" "An Album Folder"

**MIDI files** (.mid) are arranged for the console's FM synth and sound chip: bass, melody,
chords and drums, like a real Mega Drive soundtrack, in a few KB. How good it sounds depends on the
MIDI: a clean transcription with separate bass, lead and drum parts works best. Needs one more
package: `python3 -m pip install pretty_midi`.

    python3 vmenu_setup.py music /Volumes/YOURCARD "Song.mid" --title "Song" --artist "Band"

- Titles, artists, albums, years and genres come from the file's tags. A file named
  "Artist - Title.mp3" works too, or set them with `--title`, `--artist`, `--album`, `--year`, `--genre`.
- Album art comes from the picture embedded in the file, or a `cover.jpg` / `folder.jpg` next to it.
  Songs with neither get a title card.
- MIDI songs can pick other FM sounds with `--patches bass,lead,counter,chords,pad` (names in
  `lib/instruments.py`). `--seconds 90` keeps only the start of a long song.
- The Jukebox holds 64 songs. To remove one, delete its line from `VMENU/MUSIC/TRACKS.TXT`
  (and its file, `T01.PCM` or `F01.FMS`, and the matching picture in `VMENU/MUSIC/ART`).

## Add your own videos

Any video file (MP4, MKV, MOV...) can play on the console: cartoons, music videos, trailers,
even whole films. The video is turned into a small launcher in the `Videos` folder plus a stream file
in `VMENU/MDV` that plays straight from the card, with sound.

    python3 vmenu_setup.py video /Volumes/YOURCARD "My Clip.mp4" --title "My Clip"

- It looks like a Mega Drive video: 256 pixels wide, 15 frames a second, 61 colours per scene.
  Flat colours (animation, cartoons, motion graphics) look best. Live action gets a stylised 16-bit look.
- It takes about 150 KB of card space a second (9 MB a minute; a 90-minute film is about 800 MB).
- Sharper, smoother or wider: `--rate 250` (more KB a second), `--fps 20`, `--wide` (320 pixels).
- Encoding runs on your computer and takes a while: a few minutes for a music video, an hour or
  more for a film. Folders work too: every video in it is added.
- Each video gets its pictures for the menu from a frame of the video, with its title.
- In the player: **START** pauses, **LEFT / RIGHT** jump 10 seconds (hold to scrub), **A** restarts.

Music and video both need **ffmpeg**: `brew install ffmpeg` (Mac), `winget install ffmpeg` (Windows) or
`sudo apt install ffmpeg` (Linux).

## License

Free for personal, non-commercial use under the PolyForm Noncommercial License 1.0.0 (LICENSE.md).
For commercial use, including selling it on or with carts, ask first.
"Mega Drive", "Genesis" and "SEGA" are trademarks of SEGA. This project isn't affiliated with SEGA or Krikzz.
