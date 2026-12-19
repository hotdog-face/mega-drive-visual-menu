# md-video: full-motion video for the Mega Drive / Genesis

`tools/encode.py` turns any video file that ffmpeg can read into a self-contained
Mega Drive ROM. The ROM holds a small player plus the clip, with synced 8-bit PCM
audio, a title card, and a pause screen. Clips up to 4 MB are plain ROMs; larger
ones use the Sega/SSF mapper (tested up to 10 MB, designed for about 8–15 MB).

```
make                                    # builds the player (build/player.bin)
python3 tools/encode.py IN.mp4 -o build/clip.md --title "My Clip"
python3 tools/encode.py IN.mp4 -o build/clip.md --mode h40 --start 30 --duration 45
python3 tools/encode.py IN.mp4 -o build/clip.md --max-size 4      # fit a plain 4 MB ROM
```

Requirements: Python 3 with numpy and Pillow, ffmpeg (`/opt/homebrew/bin/ffmpeg`),
and the m68k-elf gcc toolchain (only to rebuild the player). `python3 tools/mkdemo.py`
generates the colourful test clip `samples/neon.mp4` (three cel-shaded scenes and a
synthesised 120 BPM track), so nothing has to be downloaded.

## What it looks like (measured in BlastEm)

| | H32 (default) | H40 (`--mode h40`) |
|---|---|---|
| Picture, 16:9 sources | 256 × 168, letterboxed | 320 × 168, letterboxed |
| Picture, 4:3 sources | 256 × 200 | 320 × 200 |
| Frame rate | 15 fps (59.92 / 4), with 20 and 30 fps available | same |
| Colours | 4 palettes × 15 + black, re-chosen per scene; 4×4 ordered dither | same |
| Audio | 8-bit mono PCM through the YM2612 DAC, 13.3 kHz (10.7 / 8.9 kHz optional) | same |
| DMA budget per field (16:9) | 8.1 KB (85 blank lines) | 10.2 KB |
| DMA budget per field (4:3) | 4.8 KB (53 blank lines) | ~5.9 KB |
| Default data rate | 150 KB/s for video and audio together | same |
| ROM per minute at the default rate | ~9 MB for busy content, ~5 MB for calm content | ~9.5 MB |

**Achievable fps (measured).** The player's DMA keeps up with **30 fps in both
modes**. At 30 fps with no rate cap, a 24 s stress clip streamed 381 KB/s in H40
(~390 new tiles per frame, 46 % of the picture) and 317 KB/s in H32. Debug builds
flash the border red on any late frame; whole-clip recordings showed **zero late
frames**. At the default 150 KB/s the limit is the data rate, not the
console, so **15 fps is the default**. Use `--fps 20/30` with a higher `--rate`
(and a bigger ROM) for fast action.

**Measured rate examples** (all files are in `build/`):

| Clip | Settings | Size | Rate |
|---|---|---|---|
| `neon.md` (24 s, the generated demo) | H40, 15 fps | 3.87 MB, plain | 162 KB/s, 9.5 MB/min |
| `neon_h32.md` (the same clip) | H32, 15 fps | 3.70 MB, plain | 154 KB/s, 9.0 MB/min |
| `neon60_ssf.md` (60 s) | H40, 15 fps | 10.0 MB, SSF | 169 KB/s, 9.9 MB/min |
| `neon60_4mb.md` (60 s, `--max-size 4`) | H40, 15 fps | 3.99 MB, plain | 67 KB/s, softer and more holds |
| `testsrc2.md` (8 s test pattern) | H32, 15 fps | 0.72 MB | 82 KB/s, 4.8 MB/min |

So a plain 4 MB ROM holds about **25 s at full quality** or about **1 minute at
reduced quality**. An SSF ROM of 8–15 MB holds **about 1 to 1.5 minutes** at the
default rate.

**Expected quality on a CRT.** Flat-coloured material (anime, cartoons, motion
graphics) looks best: clean edges, solid fills and smooth dithered gradients. The CRT's
blur hides the 4×4 dither entirely. Live action works, but at 61 colours per scene
skin tones and dark gradients band, so expect a stylised "16-bit" look. The
weak spot is full-screen motion: pans, zooms and rotating backgrounds change
every tile in every frame. Up to the bandwidth limit the encoder updates the
tiles that matter most. Beyond it, rather than smear, it holds a frame
(`--min-fps`, default 7.5) and updates cleanly. If a long pan still looks
blocky, raise `--rate`.

## Controls

* **Title card**: a blurred key frame with the title, the length and format, an accent bar
  in the clip's most saturated colour, and a pulsing "PRESS START". START, A, B or C plays
  the clip, which also starts by itself after `--title-wait` seconds (default 6; 0 = wait).
* **START**: pauses. The picture dims (shadow mode) and the pause card shows "II PAUSED",
  the time as `0:09 / 0:24`, a progress bar and the hints "START Resume · A Restart".
  Audio stops cleanly; on resume, audio and video carry on in sync.
* **A**: restarts the clip (fade out, then play from 0:00).
* **RIGHT / LEFT** (YouTube style): each tap jumps 10 s forward / back. Taps add up
  (`>> +10s`, `+20s`, `+30s` ...; switching direction starts again from the current position),
  and the jump happens 0.4 s after the last tap. While you tap, the video keeps playing and a
  bar along the bottom of the picture shows where you will land, with the time
  (`0:23 / 1:00`). **Hold** LEFT/RIGHT (over 1/3 s) to **scrub**: the picture freezes, audio
  stops, and the bar and time move faster the longer you hold (from 6× up to the whole clip
  in about 2.5 s). Release to jump there. The bar and time stay up for 1.5 s after a jump.
  Jumping past the end plays the last frames and then loops or returns to the title, as at
  the normal end. LEFT/RIGHT on the pause card resume and jump.
  The jump lands on the exact frame and shows black for 2–23 fields (0.03–0.4 s; see Seeking).
* **At the end**: fades out, then either loops (`--end loop`, the default) or goes back to
  the title card (`--end title`).

## How it works

**The picture is a tile cache.** The screen is 8×8 tiles. Each frame is a name-table
delta (which tile and which palette goes in each cell) plus only the tiles that are
new. About 1,700–1,900 free VRAM tile slots act as a cache:
* Unchanged areas cost nothing.
* Repeated tiles are sent once (deduplicated by content).
* A tile that is still in VRAM from an earlier frame is reused.

Each cell then gets one of three treatments, ranked by benefit (error of keeping the old
tile minus error of the new one):
* Keep the old tile.
* Point at a cached copy.
* Upload a new tile.

The error is measured on a 2×2-blurred image (roughly what a CRT shows) plus a
little per-pixel error. A credit-based rate control spreads the data rate, and new scenes may
borrow ahead.

**Palettes.** Scenes are split at hard cuts (a jump in the colour histogram), when the
palettes stop fitting (a fade or a pan into new colours), or every `--scene-len` seconds.
Per scene, k-means on tiles in a perceptual RGB weighting builds 4 palettes × 15
colours. They are snapped to the console's measured DAC levels (0, 52, 87, 116, 144,
172, 206, 255) so what the encoder sees is what the VDP outputs. Palette 0 always
holds black and white for the pause card. Dithering is a 4×4 Bayer pattern on luminance
with per-palette strength. Because the pattern is fixed to the screen, still areas stay
bit-identical from frame to frame and cost nothing.

**Bandwidth.** All video data goes to VRAM by DMA straight from ROM; the 68000 only
programs the DMA. The DMA window is vertical blank **plus the letterbox lines**: a
horizontal interrupt every 8 lines turns the display off just below the picture and back
on just above it, so a 16:9 clip gets 85 blank lines per field instead of 38. The HINT
handler checks the V counter rather than counting interrupts, so a late interrupt can't
desynchronise it.

Name tables are double-buffered (the swap is a register write during blank). A frame is
shown only once all of its tiles and name-table entries are in VRAM, so there is no
tearing.

The encoder models the player's real cost:
* DMA at the measured blank rate (132 / 165 B per line).
* About 1.8 lines of 68000 time per DMA op.
* The swap and audio queueing.

It plans each frame at no more than 90 % of its time, so the player can catch up after
a hiccup. A frame over budget is redone with fewer tiles, or held (full refreshes).

**Audio.** The Z80 plays 8-bit PCM through the YM2612 DAC, paced by YM Timer A
(13,317 Hz = 53.69 MHz / 4032). It reads the samples straight from ROM through its bank
window (0x8000, bank register 0x6000) into a 256-byte ring.

The 68000 queues chunk pointers into Z80 RAM. Each frame carries exactly the samples
for its display time; samples per field are 12445/56, an exact fraction of the same
crystal. Because of that, audio cannot drift from video however long the clip.

While a DMA is running the Z80 is told (a flag in its RAM) not to touch the 68k bus.
It keeps playing from its ring, and the ring covers the whole blank. The
encoder normalises the level, soft-limits, adds first-order noise shaping and starts the
audio 8 ms early to cancel the ring's latency.

**Big ROMs (SSF).** Over 4 MB (or with `--ssf`), the header says `SEGA SSF` and the
ROM is padded to 512 KB banks. Bank 0 is fixed: it holds the player, the clip header,
the title card and the pause graphics. The stream rotates through slots 1–7
(0x080000–0x3FFFFF, registers 0xA130F3–0xA130FF), keeping banks b−1 … b+5 mapped
around the frame being played. The Z80 reads audio through the same mapped slots.

**Seeking.** About every 5 s (`--seek-every`) and at each new scene (at least 1.5 s after
the last one), the encoder makes a *seek point*: a frame that needs nothing from earlier
frames. Its tile cache is treated as empty (every tile on screen is uploaded, nothing older
is reused), the palette is sent again, and both name tables are written in full (this frame's
and the next one's). From there on, frames only refer to tiles uploaded since the seek point.
If the full refresh doesn't fit the frame time, the frame is held, like a palette change.
A seek table in bank 0 lists each seek point's packet address and clip time.

To jump, the player stops the audio (Z80 flush), switches the display off, maps the SSF banks
around the seek point from scratch (bank *b* always lives in slot (*b*−1) mod 7 + 1), and
decodes from the seek point up to the frame on screen at the target time. With the display
off, DMA runs at full speed: about 4–5 fields per second of stream in H40 and 6 in H32. It
then shows that frame and restarts the audio from that frame's own chunk pointers, as after a pause, so
sync is the same as in normal playback. The overlay (bar, time, indicator) is sprites in 64
VRAM tiles (0xB800–0xBFFF) that the encoder never uses for video, so it can be drawn while the stream
keeps uploading.

Cost, measured on `samples/neon60.mp4` (H40, SSF, default 150 KB/s): 12 seek points; the
seek frames carry 271 KB (2.7 % of the stream), but the rate control pays for that by
uploading a little less in the following frames. The stream grew by only 19 KB
(+0.2 %: 9.964 MB against 9.944 MB without seek points), the ROM is still 10 MB, and held
frames went from 244 to 242. The VRAM tile cache is 64 tiles smaller (1,706 instead of 1,770
in H40). `tools/seekcheck.py ROM` proves the seek points: it decodes every frame linearly and
again from each seek point with random VRAM, and compares every picture.

## ROM format (`MDV2`)

| Address | Contents |
|---|---|
| 0x000000 | Vectors, Sega header (the encoder fills in the title, size and checksum), player code (~10 KB), Z80 driver |
| 0x010000 | Clip header `ClipHdr` (see `src/main.c`, 128 bytes reserved): magic `MDV2`, flags (H40, SSF, letterbox, end-title, debug), bank count, frame count, first frame, HINT lines, V-counter window, DMA bytes per line, Timer A value, title card, pause graphics, total ticks, audio rate, samples per tick (num/den), autopilot, seek table address and count |
| after it | Pause and seek overlay graphics (sprites, small glyphs, 8×16 seek glyphs, overlay layout), title card (palette, map, tiles), autopilot script, seek table `{u32 packet, u32 tick}` × n (bank 0), then the frame packets |

Frame packet: `FrameHdr` (next packet, op count, flags with bit 0 = new palette and
bit 1 = show NT B, ticks on screen, 2 audio chunk pointers and lengths) + ops
`{u32 src, u16 vram_dst, u16 words}` + palette + name-table data + tiles + audio.
Ops never cross a 128 KB boundary (a VDP DMA limit), and audio chunks never cross
32 KB (the Z80 window). Version 2 (`MDV2`) added the seek table, the seek overlay data and
the reserved overlay tiles. Each ROM carries its own player, so older `MDV1` ROMs still play,
but they have no seeking. Re-encode them to get it.

## Encoder options

`--fps 30|20|15|12|10` · `--mode h32|h40` · `--size WxH` · `--start/--duration` ·
`--title/--subtitle/--no-title-card/--title-wait` · `--end loop|title` ·
`--rate KB/s` or `--max-size MB` · `--min-fps` (frame holding in heavy motion) ·
`--quality` (lower = more detail, bigger) · `--audio 13|10|8` · `--gain dB` ·
`--sat` · `--vf/--af` (extra ffmpeg filters, applied first; for example `--vf crop=480:360`) ·
`--scene-len` · `--seek-every` (seconds between seek points, default 5) · `--ssf` (force the mapper) · `--preview DIR` (PNG frames of exactly
what the console will show, next to the source) ·
`--debug` and `--autopilot "SEC:BUTTON,..."` (test builds; buttons START, A, B, C, LEFT, RIGHT,
UP, DOWN, and HOLD_LEFT / HOLD_RIGHT, which stay held until RELEASE).

Encoding runs at about 3× real time on an M-series Mac.

## Limits

* One clip per ROM. The menu shows SSF/over-4 MB ROMs through Krikzz's OS (see HANDOFF.md).
* The picture is always full screen width; height is 168 (16:9), 200 (4:3) or set with `--size`.
* There are 61 colours per scene and only 4 palettes, so a busy multicoloured scene
  forces compromises in some tiles.
* Fast full-screen motion is bandwidth-bound (see above). 30 fps is possible, but
  costs about 18–22 MB per minute.
* Audio is mono 8-bit. 13.3 kHz is clean for music and speech; it has a little hiss
  that the noise shaping pushes up in frequency.
* Pausing restarts the audio at the current frame. Up to ~8 ms of audio is dropped
  there, which you won't hear.
* 4:3 full-height clips have half the DMA time of 16:9. In testing, the first few frames
  after start were one field late (a 16 ms slip at 0.4 s).

## How it was verified (BlastEm 1.0, sound output off)

* **Screenshots** in `shots/`: title card, three demo scenes in H40, pause card, 10 MB SSF
  ROM at 40 s and 55 s, and the test pattern.
* **A/V sync** (`build/av/avsync_final.{apng,wav,log}`): `samples/avsync.mp4` flashes a
  white box and beeps once per second. From the recording, beeps came exactly 1.000 s
  apart (audio clock correct). Video flashes landed 0 to +14 ms after the beeps, within
  one 15 fps frame of quantisation; the mean offset was 7 ms.
* **Lateness**: `build/av/lateh40.apng` and `lateh32.apng` record 25 s of the 30 fps
  no-cap stress builds (`build/f_h40_30x.log`, `f_h32_30x.log`); no frame showed the
  red late border.
* **SSF**: `build/av/ssf60.{apng,wav}` record 37 s of the 10 MB clip, including the loop back
  to the start. There were no late frames, the picture was intact after every bank
  switch, and audio was continuous (no 50 ms block below 5 % of median level).
* **Seeking** (2026-12-17): `tools/seekcheck.py` passes on `build/neon60_seek.md` (12 seek
  points, H40 SSF) and on the H32 and avsync test builds in `build/seektest/`. BlastEm
  recordings of autopilot scripts (`build/av/final_n60_{a,b,c}.apng`, `final_h32_b.apng`) cover
  tap jumps forward and back (across SSF banks), stacked taps (+50 s, −30 s), scrubbing both
  ways, jumping to 0:00 and to the end (then loop), and pause → RIGHT.
  The first picture after every jump is intact (`build/seektest/after_each_jump.png`, stills in
  `shots/seek_*.png`). Debug builds show `L0 D0` on the pause card after several jumps (no late
  frames). A/V sync after jumps (`build/av/seek_av.apng`, avsync clip) stays within the same
  one-frame band as normal playback.
* **Controls**: `build/av/ctl.apng`, plus autopilot runs of title → START → A
  (restart) → end → title card, and pause/resume (`shots/neon_pause_overlay.png`).

## To verify on the real console (Mega EverDrive Pro, US Genesis, Sony CRT)

1. **The SSF mapper on the EverDrive Pro**: `build/neon60_ssf.md` (10 MB). Check that it
   boots through Krikzz's OS, the picture stays intact through 0:30–1:00 (all banks
   rotate), and it loops cleanly. Check the largest size the OS accepts: 15 MB?
2. **The Z80 reading through SSF-mapped slots**: listen for glitches or noise after
   ~0:25 in the 10 MB clip. That is where the audio comes from remapped banks.
3. **Display-off letterbox DMA**: turning the display off and on mid-frame with HINT
   should show nothing in the black bars. Look for a flickering line at the top or
   bottom of the picture, or CRAM dots in the borders. Also confirm the DMA timing
   (debug build `build/avsync.md` shows `L0 D0` on pause if no frame was late).
4. **Z80 timing margin**: at 13.3 kHz the driver has ~30 Z80 cycles of slack per sample. If
   real hardware has more bus contention, audio would run slow or crackle. If it does, use
   `--audio 10`.
5. **A/V sync by ear and eye**: `build/avsync.md` (debug build, auto-pauses at 20 s) should
   show the beep and the white box together.
6. **CRT look**: dither visibility and palette brightness (DAC levels measured in emulation).

## Files

* `tools/encode.py`: the encoder. `tools/mkdemo.py`: test clip generator.
* `tools/seekcheck.py ROM`: checks that every seek point is self-contained (see Seeking).
* `tools/avcheck.py`: runs BlastEm headless-ish (sound driver off), records video and
  audio, and measures flash/beep timing. `tools/emushot.sh`: window screenshots at
  given times. `tools/winid.swift`: finds the BlastEm window.
* `tools/z80asm.py`: a tiny Z80 assembler for `src/z80drv.asm`.
* `src/main.c` (player), `src/sega.s` (vectors, header, interrupts), `src/z80drv.asm`
  (PCM driver), `src/pad.c` and `src/rom.ld` (from md-menu).
* `samples/`: generated test clips. `build/`: sample ROMs, logs, previews
  (`build/prev_neon/`) and recordings. `shots/`: screenshots.
