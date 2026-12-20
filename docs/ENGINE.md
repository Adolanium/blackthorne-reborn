# Engine architecture

The engine keeps the original game's memory model and runs its actor scripts
unchanged, so behaviour matches the original wherever the port is complete.

| Module | Role |
|---|---|
| `src/data/` | DATA.DAT access, LZSS, level/tile/sprite decoding, XMIDI parsing. No game state. |
| `src/engine/machine.h` | The memory the logic works on: the 64 KiB data segment (initialised from BTHORNE.EXE), the map segment, scripts, tileset, sprite memory and banks. |
| `src/engine/vm*.cpp` | The actor script interpreter and every routine the opcodes reach: animation and sprite parts, spawning, collision, probes, text boxes, palettes, sound events. |
| `src/engine/game.cpp` | Boot, level loading (`sub_105B4`), the per-tick main loop (`sub_10043`), HUD state, palette cycling, tile animation, shake. |
| `src/render/` | Reference screen, optional visibility masks, 2x lighting and material pass, display filters. |
| `src/audio/` | Shared stereo mixer for VOC, music, MIDI effects, contacts and ambience. System MIDI fallback on Windows. |
| `src/game/` | The `blackthorne` executable. |
| `src/viewer/` | Level / sprite viewer with an engine play mode and screenshot options. |
| `tests/` | Format and VM tests, plus `btprobe` for tracing an actor with scripted input. |

Names like `sub_1115D` refer to routines in the original BTHORNE.EXE (IDA
addresses), so every behaviour can be traced back to the code it ports.

## Sound ownership

The player sends queued events to `Audio::handle` after each tick, then calls
`Audio::update` with the live machine. SoundFont songs and effects have
separate voice pools, so a note-off in one pool cannot cut the same note in
the other. Both use the mixer's 44,100 Hz clock. A system MIDI device has
one shared port and applies gain to note velocity. It is outside the PCM
mix and offline capture.

A hover bomb starts one travel voice. A corner keeps that voice moving.
The matching stop, loss of the bomb actor or disabling sound ends it.
A destructible door releases its latch when the cell clears, sustains a
low rumble while nearby fragments move and settles when they disappear.
Changing rooms clears the mechanism state. One continuous noise field
crossfades between regional spectra. The output limits peaks after mixing.

A quick load discards effects from the abandoned timeline and restarts
the saved song if it was active. Saves have no sample cursor. A previous
save stays in place until its replacement has been written and closed.
