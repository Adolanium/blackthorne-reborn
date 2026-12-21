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

## Vista

Press F4 to select the 4× presentation. F6 compares it with classic.
Press F4 again from Vista for the standard 2× mode. `vista=1` stores the
choice independently of `enhanced`. On the command line, `--vista 1`
selects Vista and `--enhanced 0` always requests the reference renderer.

The player uses the same displayed page, camera, live palette, equipment
frames and part priorities in each mode. It reconstructs corners from
neighbouring strokes at 1280×960, or 1728×960 with the side columns. A
separate coverage mask isolates visible actor parts for relief shading.
The colour and coverage stencils overlap each 24-pixel work block. A
foreground occluder or text cell takes precedence at an outline.

The tile-only view identifies empty spaces connected to distant scenery
before actors are shaded. The palette row and cell class distinguish
scenery drawn in the foreground pass, including forest interiors and
distant waste silhouettes. The mine waterfall uses the level clock and
map coordinates. Action lights and debris follow the visible effects.
The VM never reads the resulting image. Non-gameplay screens retain the
existing presentation.

### Optional local artwork

Place opaque RGB BMPs in `packs/vista` next to the executable. A custom
`--packs` directory contains the `vista`, `strata` and `foley` subfolders.
Each image must be between 64 and 4096 pixels on each axis. Files can be
replaced independently. Toggle F4 out and back to reload them.

| Files | Purpose | Runtime size |
| --- | --- | --- |
| `mine.bmp`, `forest.bmp`, `waste.bmp`, `keep.bmp` | Distant environments in the region order above | 1536×960 |
| `panel.bmp` | Side rails with the middle half reserved for inventory | 256×896 |
| `sill.bmp` | Bottom trim with the middle caption rows and last item protected | 1280×64 |

The player fits each plate once at load time. The camera samples a crop
with a small offset as the player moves. Keep the distance free of actors,
pickup silhouettes and level geometry. A missing plate leaves the map
visible. Missing trim leaves the original frame. The optional files stay
local. The 4× pass also accepts the existing material maps, with 512 samples
per side recommended.

## Relief

Use F3 to enter Relief or return to Vista. F4 steps from Relief to Vista
and then to the 2× view. F6 compares the selected view with Classic.
`relief=1` remembers the selection. `--relief 1` requests it on startup.
On Windows, select SDL's Direct3D 11 renderer on a device supporting
feature level 11.0 or higher. If the backend lacks this device or setup
fails, the player uses Vista. Menus and movies use the existing renderer.

### Geometry and compositing

The camera uses an orthographic projection. A map pixel still covers four
output pixels on each axis. F7 changes the internal target from 1280×960
to 1728×960, including the inventory and caption strip. The side columns
reveal neighbouring tiles without enabling actors in the next room.

- Two native-resolution stencils record terrain and the frontmost layer
  of the displayed page. They preserve priority, including posts in front
  of actors, water behind platforms and text over the world.
- A room mesh models rock fractures, tree trunks, sandstone, recesses and
  blue masonry. Fixtures follow the live tiles. A blast changes the door
  mesh when the map changes. The cache key includes visible cells, camera,
  level and width. A held frame reuses the last texture.
- The part pool sets each pose and facing direction. Recognised poses
  receive shaped body and equipment surfaces. Less certain poses use
  curved surfaces following the current outline. Unrecognised banks and
  small effects retain their drawn parts. Collision remains in the VM.
- A depth buffer resolves the triangles. Material normals, nearby
  lights, contact shading, moving water, mist and an exposure pass
  supply the lighting. These passes run in an isolated command list on
  the SDL device. Normal play presents the resulting texture directly.
  Recording reads it back once per simulation tick.

### Player meshes

Relief loads an optional `packs/relief/player.btf` when entering the mode.
The player pose comes from the displayed page. Using the live script state
here can put a weapon change one tick ahead of the hands. The renderer
checks that the two 16×16 head cells and the 32×32 body still form one
32×48 frame in the player bank. A left-facing pose reflects positions,
normals and triangle winding. Missing poses, displaced cells or an invalid
pack leave the normal outline reconstruction in use. Collision, frame
holds and saves are independent of mesh selection.

Actors share a separate depth buffer. The renderer limits drawing to the
rectangle containing the actors and requests four samples per pixel,
then two, then one, depending on device support and allocation. Resolving
over transparent black preserves fractional edge coverage. The compositor
keeps foreground tiles, text and uncovered effects in front.

The pack format is little-endian, with a 64 MiB file limit.

- Start with four bytes `BTF1` and a 16-bit unsigned pose count (1–1024).
- For each pose, write a unique 16-bit frame ID, a 16-bit vertex count
  (at least three) and a 32-bit index count (a positive multiple of three,
  at most 300,000). Counts and indices are unsigned.
- Each 18-byte vertex contains three signed 16-bit position components
  scaled by 512, three signed 16-bit unit normal components scaled by
  32,767, then six bytes for red, green, blue, roughness, metalness and
  a reserved zero. Position bounds in frame coordinates are −2 to 34
  for x, −2 to 50 for y and 10 to 35 for z. The origin is the top left,
  y increases downwards and larger z is closer to the viewer.
- Follow the vertices of each pose with its zero-based 16-bit triangle
  indices. Out-of-range indices, truncated records and trailing bytes
  invalidate the entire pack.

Keep packs, authoring files and captures outside version control.

### Local maps

The optional `packs/relief` directory has two opaque RGB BMPs. Each is a
2×2 atlas. Read left to right, the top row contains the mines and forest
and the lower row contains the wastes and keep. Each side must be between
64 and 4096 pixels. Keep the edges clear of borders and text.

| File | Use | Without it |
| --- | --- | --- |
| `depth.bmp` | Distant colour and atmosphere behind the live tiles | Original scenery and palette |
| `stone.bmp` | Regional material colour and small normal variations | Mesh materials |

Relief also reads the optional `strata` maps and the `vista` panel and
sill. The trim requires both images. The four individual Vista backgrounds
are used by Vista only. F3 out and back reloads the two atlases. Keep
these private files outside version control.

## Verification

Run CTest for the material importer format, missing packs, layer masks,
flash settings, held frames and controls. Use [the playback route](PLAYBACK.md)
with `--enhanced --record` for a motion comparison and `--pace` separately
for timing. Use the [reference suite](ACCURACY.md) to verify the classic
screen and game state across all levels.
