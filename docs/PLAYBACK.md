# Checking the player

Build Release and run the executable through the C1 door sequence. The
wrapper accepts the executable, the path to DATA.DAT and a scratch folder.

```
python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/route --pace
```

The first process starts C1 at (856, 396), equips a hover bomb on input
tick 40, throws, fires, climbs the ledge and runs through the door. The
door cell clears at tick 165 and the camera moves to x=1024 by tick 400.
The second process loads a checkpoint taken after 220 ticks. The script
compares the camera, player position and door state at each subsequent
refresh and requires identical last frames. Both runs are isolated from
player settings, progress and quick saves.

Use `--size 2560x1440` for a larger output. Install `psutil` to report peak
working set on Windows or sampled resident memory elsewhere. The CSV lists
zero-based input ticks, presentation passes and elapsed microseconds. Work
includes the first pass's tick, render, upload and any checkpoint write.
Held frames reuse the texture. The hidden window presents with vsync off.
`--pace` targets 60 presentations per second on a monotonic clock. The
interval measures time between returns from SDL_RenderPresent, including
the wait. It does not measure physical display scanout. The summary omits
the initial present and final screenshot readback.

For motion inspection, replace `--pace` with `--record` and use a separate
folder. This writes native BMP frames and selected PNGs at window size.
Each tick's number of CSV rows gives its duration in 60 Hz refreshes.
Capture I/O makes these runs unsuitable for timing. Keep all recordings,
states and game data out of source control.

## Combined checks

Scripted playback uses classic presentation and sound unless requested.
Use a separate directory for each capture. The recorded mix contains 735
stereo sample frames per presentation, even across fades. The route checks
this count and writes the selected backend, active modes and local pack
counts in `session.txt`.

    python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/mix --record --enhanced --foley
    python tools/route_video.py out/mix
    python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/quiet --record --enhanced --foley --mute-music
    python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/fallback --enhanced --foley --packs out/empty
    python tools/playtest.py build/Release/blackthorne.exe "<game>" out/levels --jobs 4 --enhanced --foley

To exercise the four-times path, use `--vista` in place of `--enhanced`
in either script. Use `--vista --foley` to include spatial effects. The
session log lists the number of loaded region plates. With a pack and
without one, the playback trace should show the same positions and timing
in refresh counts. Timings in microseconds depend on the system. The 4:3
route writes 480 uncompressed 1280×960 frames, about 2.2 GiB per recording.

### 3D route

On Windows with Direct3D 11, exercise both paths at the same size.

```
python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/vista-test --vista --wide --foley --size 1728x960 --record
python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/relief-test --relief --wide --foley --size 1728x960 --record
python tools/route.py build/Release/blackthorne.exe "<game>/DATA.DAT" out/relief-time --relief --wide --foley --size 2560x1440 --pace
```

A recorded widescreen run uses about 3 GiB. The route reports the active
backend, loaded packs, ticks drawn in 3D, room rebuilds and peak triangle
counts in `session.txt`. `player models` counts the loaded poses, while
`fitted ticks` counts simulation ticks where a player mesh was drawn.
Both should read zero with no player pack. Held refreshes do not add ticks.
When explicitly testing Relief, the wrapper fails
on software fallback. Normal interactive play still falls back to Vista.
For a pack-free test, add `--packs` with an empty directory. Pass
`--relief --wide --foley` to `tools/playtest.py` for the longer level runs.

The optional video command uses FFmpeg with H.264 and AAC. It encodes
the native frames in presentation order. Use the PNGs for output-size
checks. Without a SoundFont, offline playback still renders samples and
procedural sound but cannot include system MIDI. Use CTest for direct hits,
corner starts, interrupted throws, overlapping notes, and mode changes.
