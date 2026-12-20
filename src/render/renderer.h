#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "data/archive.h"
#include "data/sprites.h"
#include "engine/game.h"

namespace bt {

// An ARGB image.
struct Image {
    int width = 0, height = 0;
    std::vector<std::uint32_t> pixels;
    void resize(int w, int h) {
        width = w;
        height = h;
        pixels.assign(static_cast<std::size_t>(w) * h, 0xFF000000u);
    }
};

struct RenderOptions {
    bool background = true;
    bool foreground = true;
    bool sprites = true;
    bool text = true;
    // Widescreen: extra columns on each side of the 256-wide playfield. They
    // show the neighbouring screens (dimmed when dim_sides is set).
    int extra = 0;
    bool dim_sides = true;
    bool shake = true;
};

// The 432x240 widescreen layout: 56 extra columns per side.
constexpr int kWideExtra = 56;

// What one frame shows: the machine state the picture is drawn from and the
// palette it is shown through (6-bit RGB triples). Game::display() is what
// the original's screen shows; live_scene() is the current state through the
// shown palette (ds:4D12h), for tools.
Scene live_scene(const Game& game);

// Draws the game's 256x224 playfield the way the original composes it: map
// layers from the live map segment, sprite parts from the part pool, the text
// layer on top, all through the current shown palette (ds:4D12h).
class Renderer {
public:
    static constexpr int kWidth = 256, kHeight = 224;

    explicit Renderer(const Archive& archive);

    // The playfield, kWidth + 2 * opt.extra wide.
    void render(const Scene& scene, Image& out, const RenderOptions& opt = {}) const;

    // The whole 320x240 screen: playfield, right inventory panel and bottom
    // bar (for levels with a HUD; other levels show the playfield centred).
    // opt.extra widens it by 2 * extra.
    static constexpr int kScreenWidth = 320, kScreenHeight = 240;
    void render_screen(const Scene& scene, Image& out, const RenderOptions& opt = {}) const;
    void render_screen(const Game& game, Image& out, const RenderOptions& opt = {}) const;  // game.display()

private:
    // Optional record of which pass actually won at each playfield pixel.
    // The enhanced path needs the same masks, dirty-cell order and camera
    // origins as the reference image, including on partly obscured actors.
    friend class EnhancedRenderer;
    friend class ReliefRenderer;
    enum class Layer : std::uint8_t { Empty, Back, Front, BackCover, FrontCover, Sprite, Text };
    struct Layers {
        std::vector<Layer> pixels, tiles;
        int x, y, back_x, back_y;
        int screen_x, screen_y, shift;
    };
    void compose(const Scene& scene, Image& out, const RenderOptions& opt, Layers* layers) const;
    void playfield(const Scene& scene, Image& out, const RenderOptions& opt, Layers* layers,
                   Image* underlay = nullptr) const;

    // A map layer: cells at `layer_offset` in the map segment, `row_bytes` per row,
    // `width` x `height` cells, viewed from (cam_x, cam_y).
    void draw_layer(const Scene& scene, std::uint16_t layer_offset, int row_bytes, int width, int height, int cam_x, int cam_y,
                    int pass, Image& out, Layer* mask, Layer layer) const;
    void draw_parts(const Scene& scene, int cam_x, int cam_y, int priority, Image& out, Layer* mask) const;
    void draw_text(const Scene& scene, int x0, const Image* tiles, Image& out, Layer* mask) const;

    void draw_hud(const Scene& scene, Image& out) const;
    void stamp(const Scene& scene, Image& out, const std::vector<std::uint8_t>& pixels, int size, int x, int y,
               std::uint8_t colour_base) const;

    struct Panel {
        int width = 0, height = 0;
        std::vector<std::uint8_t> pixels;
    };
    Panel side_panel_, bottom_bar_;
    std::vector<std::vector<std::uint8_t>> item_icons_;  // 32x32, resource 0x4C
    std::vector<std::uint8_t> selection_frame_;         // 32x32, resource 0x4D frame 0

    struct Glyph {
        std::array<std::uint8_t, 64> pixels;  // values 0-3 = palette entries 0-3
        std::array<std::uint8_t, 8> mask;     // one bit per data byte, planar order
    };
    std::vector<Glyph> fonts_[2];  // entries 288/289 and the alternate 290/291
};

}  // namespace bt
