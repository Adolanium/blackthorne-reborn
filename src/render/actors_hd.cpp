#include "render/enhanced.h"
#include "render/ink.h"

#include <algorithm>
#include <array>

namespace bt {
namespace {

using Pixel = std::uint32_t;
constexpr int kBlock = 24, kBorder = 4;
constexpr int kSide = kBlock + 2 * kBorder;
constexpr int kPitch = kSide * 4;

int red(Pixel p) { return (p >> 16) & 255; }
int green(Pixel p) { return (p >> 8) & 255; }
int blue(Pixel p) { return p & 255; }
int luma(Pixel p) { return (red(p) + 2 * green(p) + blue(p)) >> 2; }
Pixel average(Pixel a, Pixel b) { return (a & b) + (((a ^ b) & 0xfefefefeu) >> 1); }
Pixel composite(Pixel bg, Pixel fg, unsigned weight) {
    const unsigned other = 256 - weight;
    return 0xff000000u | ((((bg & 0xff00ffu) * other + (fg & 0xff00ffu) * weight) >> 8) & 0xff00ffu)
                       | ((((bg & 0x00ff00u) * other + (fg & 0x00ff00u) * weight) >> 8) & 0x00ff00u);
}

// Treat the shape as a shallow relief. Two scales of the silhouette
// describe the broad form while the colour gradient picks out interior
// folds. Both fields are registered to the current animation frame.
Pixel relight(const Pixel* colour, const Pixel* mask, int strength, int lr, int lg, int lb) {
    const Pixel around = average(average(colour[-1], colour[1]), average(colour[-kPitch], colour[kPitch]));
    const Pixel albedo = average(*colour, average(*colour, around));
    const int r = red(albedo), g = green(albedo), b = blue(albedo);
    const int value = luma(albedo);
    auto slope = [&](int d) {
        return (blue(mask[2 * d]) - blue(mask[-2 * d])) + (blue(mask[5 * d]) - blue(mask[-5 * d]))
             + (blue(mask[8 * d]) - blue(mask[-8 * d]));
    };
    const int nx = slope(1), ny = slope(kPitch);
    const int shape = (nx + 2 * ny) * strength >> 14;
    const int fold = std::clamp((luma(colour[2]) + luma(colour[2 * kPitch])
                               - luma(colour[-2]) - luma(colour[-2 * kPitch])) / 9, -18, 24);
    const int rim = std::max(0, (blue(mask[kPitch]) - blue(mask[-kPitch])) * 2 +
                                 blue(mask[1]) - blue(mask[-1])) * strength >> 12;
    // Bright, nearly neutral highlights take a tighter, cooler reflection.
    // Saturated midtones and dark contours retain their local colour.
    const int spread = std::max({r, g, b}) - std::min({r, g, b});
    const int sheen = std::max(0, value - spread) * std::max(0, shape + fold) >> 8;
    const int tone = 303 + shape + fold;
    const int spill = std::clamp(236 - value, 28, 158) * strength >> 8;
    auto light = [&](int source, int local, int edge) {
        return std::clamp(((source * tone + local * spill) >> 8) + edge + sheen + fold / 3, 0, 255);
    };
    return 0xff000000u | (light(r, lr, rim / 2) << 16) | (light(g, lg, rim) << 8) | light(b, lb, rim * 5 / 4);
}

}  // namespace

void EnhancedRenderer::refine_actors(Image& out, int intensity) const {
    if (!intensity) return;
    const auto& map = layers_;
    constexpr int height = Renderer::kHeight;
    const int x0 = std::max(0, -map.screen_x), x1 = std::min(width_, native_.width - map.screen_x);
    const int y0 = std::max(0, -map.screen_y), y1 = std::min(height, native_.height - map.screen_y);
    auto visible = [&](int x, int y) {
        // The small health indicators are drawn from the sprite pool.
        return x >= x0 && x < x1 && y >= y0 && y < y1 &&
               !(y >= 8 && y < 16 && x >= map.shift + 184 && x < map.shift + 248) &&
               map.pixels[y * width_ + x] == Layer::Sprite;
    };
    // Select only blocks touched by visible parts. The border supplies the
    // complete contour stencil on either side of a block boundary.
    const int columns = (width_ + kBlock - 1) / kBlock;
    const int rows = (height + kBlock - 1) / kBlock;
    std::vector<bool> active(columns * rows);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (!visible(x, y)) continue;
            const int first = std::max(0, x - 1) / kBlock, last = std::min(width_ - 1, x + 1) / kBlock;
            for (int row = std::max(0, y - 1) / kBlock; row <= std::min(height - 1, y + 1) / kBlock; ++row) {
                active[row * columns + first] = true;
                active[row * columns + last] = true;
            }
        }
    }

    Image source, matte, colour, coverage;
    source.resize(kSide, kSide);
    matte.resize(kSide, kSide);
    std::array<Pixel, kSide * kSide> background{};
    constexpr int offsets[] = {-1, 1, -kSide, kSide};
    for (int block = 0; block < columns * rows; ++block) {
        if (!active[block]) continue;
        const int bx = block % columns * kBlock, by = block / columns * kBlock;
        for (int j = 0; j < kSide; ++j) {
            const int y = by + j - kBorder, sy = y + map.screen_y;
            for (int k = 0; k < kSide; ++k) {
                const int x = bx + k - kBorder, sx = x + map.screen_x;
                const int i = j * kSide + k;
                const bool actor = visible(x, y);
                matte.pixels[i] = actor ? 0xffffffffu : 0;
                source.pixels[i] = actor ? native_.pixels[sy * native_.width + sx] : 0;
                background[i] = !actor && x >= x0 && x < x1 && y >= y0 && y < y1
                    ? out.pixels[(sy * 4 + 1) * out.width + sx * 4 + 1] : 0;
            }
        }
        // Extend the actor's own colour one cell past its silhouette before
        // reconstruction. Backdrop colours must not enter a hand, an outline
        // or a moving glint. Keep coverage separate from colour throughout.
        for (int j = 1; j < kSide - 1; ++j) {
            for (int k = 1; k < kSide - 1; ++k) {
                const int i = j * kSide + k;
                if (matte.pixels[i]) continue;
                Pixel p = 0;
                for (int d : offsets)
                    if (matte.pixels[i + d]) p = p ? average(p, source.pixels[i + d]) : source.pixels[i + d];
                source.pixels[i] = p;
            }
        }
        ink4x(matte, coverage);
        ink4x(source, colour);
        for (int y = std::max(by, y0); y < std::min(y1, by + kBlock); ++y) {
            for (int x = std::max(bx, x0); x < std::min(x1, bx + kBlock); ++x) {
                const int i = y * width_ + x;
                const int cell = (y - by + kBorder) * kSide + x - bx + kBorder;
                const bool actor = matte.pixels[cell] != 0;
                const auto layer = map.pixels[i];
                if (!actor && layer != Layer::Back && layer != Layer::Front && layer != Layer::Empty) continue;
                if (!source.pixels[cell]) continue;
                const auto& light = lights_[i];
                const int sx = x + map.screen_x, sy = y + map.screen_y;
                const int base = 4 * ((y - by + kBorder) * kPitch + x - bx + kBorder);
                for (int j = 0; j < 4; ++j) {
                    auto* row = out.pixels.data() + (sy * 4 + j) * out.width + sx * 4;
                    for (int k = 0; k < 4; ++k) {
                        const int at = base + j * kPitch + k;
                        const auto* m = coverage.pixels.data() + at;
                        const int a = (4 * blue(*m) + blue(m[-1]) + blue(m[1]) +
                                       blue(m[-kPitch]) + blue(m[kPitch]) + 4) >> 3;
                        if (!actor && a == 0) continue;
                        const Pixel lit = relight(colour.pixels.data() + at, m, intensity, light.r, light.g, light.b);
                        if (a == 255) {
                            row[k] = lit;
                            continue;
                        }
                        Pixel underneath = row[k];
                        if (actor) {
                            // A rounded corner can uncover a small fraction
                            // of the adjacent scenery. Sample only a visible
                            // neighbour and never expand over a front cover.
                            const Pixel u = background[cell + (k < 2 ? -1 : 1)];
                            const Pixel v = background[cell + (j < 2 ? -kSide : kSide)];
                            underneath = u && v ? average(u, v) : u ? u : v ? v : lit;
                        }
                        row[k] = composite(underneath, lit, a);
                    }
                }
            }
        }
    }
}

}  // namespace bt
