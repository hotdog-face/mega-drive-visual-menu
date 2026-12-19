# music: the FM song compiler

The Jukebox plays two kinds of track (see `release/README.md` for adding them with the setup tool):

- `T01.PCM`: a recording, 8-bit mono at 17,547 Hz (`tools/mkmusic.py`).
- `F01.FMS`: a song for the console's own sound chips: YM2612 FM, the SN76489 PSG and DAC drums.

FM songs are written in a small tracker-style language (`mdsong.py`, documented at its top),
compiled by `songc.py` with the sounds in `instruments.py`, and packed for the Jukebox's player
(`src/fmplay.c`) by `tools/mkfms.py`. The drum kit is synthesised by `tools/mksamples.py`.

`midi2song.py` arranges a MIDI file into that language: the bass track on FM 1, the melody on FM 2,
a counter-melody on a PSG square, chords on FM 3-5 and the General MIDI drums on the DAC and noise
channels. Needs `python3 -m pip install pretty_midi numpy`.

    python3 music/midi2song.py song.mid song.py --title "Song" --sub "Artist"
    python3 tools/mkfms.py OUT_DIR song.py          # OUT_DIR/F01.FMS + TRACKS.TXT
