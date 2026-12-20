# Visuals: where every pixel comes from

This is the starting point for making the game look better (higher-resolution
art, regenerated graphics, shaders) without breaking the faithful game
underneath.

## What drives the picture

The game logic never looks at pixels. `Game` advances the original's state
one frame at a time. `Game::display()` returns a `Scene`: the machine state
the original drew its last page from, plus the palette its VGA DAC was
showing. `Renderer::render_screen(scene)` turns that into a 320x240 ARGB
image. In widescreen it is 432x240. The display filters in
`src/game/main.cpp` then scale it.

Everything visible comes from these sources, all inside `Scene::machine`:

| What | Where the data is | Drawn by |
|---|---|---|
| Map tiles (background and foreground layers) | `Machine::tiles` (8x8 planar, 64 bytes each) and `tile_masks`. Each 16x16 cell is a metatile of four tile words: bits 6-15 are the tile, 4-5 flip, 3 "in front", 0-2 palette row | `Renderer::draw_layer` |
| Sprites (actors, effects) | Parts in the part pool (ds:452h onwards: flags, x, y, size, frame offset/segment, colour base). Frame pixels are in `Machine::frames` / `statics`, 9-byte rows `[mask][8 px]`, Mode X planar | `Renderer::draw_parts` |
| Text and dialogue boxes | The 32x28 text layer at ds:2D08h. Glyphs come from fonts 288/289 (290/291 for captions) | `Renderer::draw_text` |
| HUD | Side panel (DATA.DAT entry 73), bottom bar (74), item icons (resource 4Ch), selection frame (4Dh), item names from the font | `Renderer::draw_hud` |
| Colours | `Scene::palette`, 256 entries of 6-bit RGB. Pixels 0-15 take the tile row or part colour base; pixels 16-255 are absolute colours | `colour()` |

Palette effects are cycling, fades, tints and the dark menu. They change the
palette only, never the pixel indices. Keep that in mind for replacement
art: an indexed (palette-aware) replacement keeps these effects working for
free. A plain RGB replacement has to reapply them, for example by tinting
with the ratio between the current palette and the base palette at ds:4A12h.

## Enhanced rendering

F6 switches renderers. The reference renderer can record which layer won
each playfield pixel during the actual draw. This retains sprite priority,
repainted cells, text masks and foreground occlusion. The enhanced pass
samples separate world coordinates for distant and near surfaces. It copies
the HUD and text on whole pixel boundaries. The actor frames, animation
pivots, hitboxes and input windows stay in the game.

The displayed page drives light, even when a sound event arrives one tick
earlier. Flash, impact and debris ages advance only when the simulation
steps. The display reuses uploaded textures between ticks. Room changes
and quick loads discard pending particles. Widescreen dimming ramps down
over the first 24 native pixels outside the active room.

## Local materials

The executable looks in `packs/strata/` next to itself. Pass `--packs packs`
to load a working copy from the repository's ignored directory. No original
data, derived graphics, sound, packs or screenshots belong in Git.

| Levels | Area | Local file |
| --- | --- | --- |
| C0-C4 | Mine | mine.btm |
| CC-CF | Forest | forest.btm |
| DA-DD | Waste | waste.btm |
| EC-F0 | Keep | keep.btm |

Each map supplies relief at two samples per original pixel. The live palette
provides colour, fades and animation. A missing or invalid map falls back to
a built-in texture for that region. Titles and interludes keep the original
composition. A texture describes a region, so it can also affect details
such as water or sky that share its layer.

To make a local pack, provide an opaque, square PNG atlas with four equal
cells in the table's order, left to right then top to bottom. Use seamless
surface detail without baked lighting, props, characters or openings.

```
build/Release/btmaterials.exe atlas.png packs/strata 256
```

The optional side length is 128, 256 (default) or 512. The importer trims
cell borders and blends opposite edges over one eighth of the map. The
eight-byte header holds `BTM1`, log2(side) and three zero bytes. The rest
is one luminance byte per sample, row major. Map origins are (0, 0) in
their respective planes. Materials wrap on both axes.

## Verification

Run CTest for the material importer format, missing packs, layer masks,
flash settings, held frames and controls. Use [the playback route](PLAYBACK.md)
with `--enhanced --record` for a motion comparison and `--pace` separately
for timing. Use the [reference suite](ACCURACY.md) to verify the classic
screen and game state across all levels.
