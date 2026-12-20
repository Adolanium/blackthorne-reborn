#include "render/enhanced.h"
#include "render/ink.h"
#include "data/level.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <memory>
#include <string>
#include <thread>

namespace bt {
namespace {

using Pixel = std::uint32_t;
constexpr int kScale = 4;
constexpr int kHeight = Renderer::kHeight;
constexpr int kPlateWidth = 1536, kPlateHeight = 960;
constexpr int kPanelWidth = 64 * kScale;

int red(Pixel c) { return (c >> 16) & 255; }
int green(Pixel c) { return (c >> 8) & 255; }
int blue(Pixel c) { return c & 255; }
int luma(Pixel c) { return (red(c) + green(c) * 2 + blue(c)) / 4; }
Pixel rgb(int r, int g, int b) {
    return 0xff000000u | (std::clamp(r, 0, 255) << 16) | (std::clamp(g, 0, 255) << 8) | std::clamp(b, 0, 255);
}
Pixel gain(Pixel p, unsigned n) {
    return 0xff000000u | (((p & 0xff00ffu) * n >> 8) & 0xff00ffu) | (((p & 0xff00u) * n >> 8) & 0xff00u);
}
Pixel mix(Pixel a, Pixel b, unsigned n) {
    const auto m = 256 - n;
    return 0xff000000u | ((((a & 0xff00ffu) * m + (b & 0xff00ffu) * n) >> 8) & 0xff00ffu)
                       | ((((a & 0xff00u) * m + (b & 0xff00u) * n) >> 8) & 0xff00u);
}

bool load_plate(const std::filesystem::path& file, Image& target, int w, int h) {
    using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
    target = {};
    Surface src(SDL_LoadBMP(file.string().c_str()), SDL_DestroySurface);
    if (!src || src->w < 64 || src->h < 64 || src->w > 4096 || src->h > 4096) return false;
    target.resize(w, h);
    Surface dst(SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ARGB8888, target.pixels.data(), w * 4), SDL_DestroySurface);
    if (!dst || !SDL_BlitSurfaceScaled(src.get(), nullptr, dst.get(), nullptr, SDL_SCALEMODE_LINEAR)) {
        target = {};
        return false;
    }
    return true;
}

unsigned noise(unsigned n) {
    n = (n ^ (n >> 16)) * 0x7feb352du;
    n = (n ^ (n >> 15)) * 0x846ca68bu;
    return n ^ (n >> 16);
}

// Two fixed inserts, one per slot state. The selected inventory item is
// live. Only the uncovered, black part of the inset receives the trim.
Pixel slot_pixel(int x, int y, bool active) {
    const int u = std::min(x, 127 - x), v = std::min(y, 119 - y);
    const int d = std::min({u, v, (u + v - 14) * 7 / 10});
    const int light = std::clamp(d / 5, 0, 8);
    if (d < 2) return 0xff070604;
    if (d < 4) return active ? 0xffd6a860 : y < 60 ? 0xff634730 : 0xff2d231c;
    return active ? rgb(9 + light, 24 + 3 * light, 28 + 3 * light)
                  : rgb(6 + light, 9 + light, 12 + light);
}

const auto& slot_art() {
    static const auto slots = [] {
        std::vector<Pixel> pixels(2 * 120 * 128);
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 128; ++x)
                pixels[y * 128 + x] = slot_pixel(x, y % 120, y >= 120);
        return pixels;
    }();
    return slots;
}

// The curtain runs behind the actors. Two bands travel at different speeds
// through the original animated cells, anchored to their map coordinates.
int stream(int x, int y, int phase) {
    auto band = [](int u, int v) {
        unsigned seed = unsigned(u) * 0x32d57u + unsigned(v >> 6);
        const unsigned a = noise(seed) >> 24, b = noise(seed + 1) >> 24;
        const int f = v & 63;
        return int((a * (64 - f) + b * f) >> 6);
    };
    return (band(x / 3, y - phase * 7) + band(x, y - phase * 13)) / 2;
}

bool water_cell(const Machine& m, int x, int y) {
    if (m.ds.u16(ds_addr::kLevelDescriptor + 0x25) != 0xb7) return false;
    const auto cell = m.cell(static_cast<std::uint16_t>(x >> 4), static_cast<std::uint16_t>(y >> 4)) & 0x3ff;
    // Both the falling columns and their broken crests use the live blue
    // palette. The centre column is present only on the wider curtains.
    return cell == 0x164 || cell == 0x166 || cell == 0x169 || cell == 0x16d || cell == 0x18a || cell == 0x18b ||
           cell == 0x110 || cell == 0x111 || cell == 0x113 || cell == 0x114 ||
           cell == 0x13a || cell == 0x13b || cell == 0x14f || cell == 0x150;
}

}  // namespace

unsigned EnhancedRenderer::load_vistas(const std::filesystem::path& directory) {
    unsigned count = 0;
    for (std::size_t i = 0; i < vistas_.size(); ++i) {
        const auto file = directory / (std::string(Materials::names[i]) + ".bmp");
        if (load_plate(file, vistas_[i], kPlateWidth, kPlateHeight)) ++count;
    }
    load_plate(directory / "panel.bmp", panel_, kPanelWidth, kHeight * kScale);
    load_plate(directory / "sill.bmp", sill_, 1280, 64);
    return count;
}

// Blank cells can be the inside of a wall or open air. Propagate the
// distant plane across connected gaps in the tile-only page. Actors,
// dialogue and the dirty-cell order must never punch holes in this mask.
void EnhancedRenderer::map_depth(const Machine& m, int area) {
    const auto& tile = layers_.tiles;
    const int n = width_ * kHeight;
    depth_.assign(n, 0);
    // Distant silhouettes can be drawn in the low-priority foreground
    // pass too. Only empty, non-covering cells can extend a vista. Derive
    // the palette row from the live metatile, independent of palette fades.
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < width_;) {
            const int wx = x + layers_.x, wy = y + layers_.y;
            const int span = std::min(width_ - x, 8 - (wx & 7));
            const auto cell = m.cell(static_cast<std::uint16_t>(wx >> 4), static_cast<std::uint16_t>(wy >> 4));
            const int offset = m.ds.u16(Machine::kMetatileTable) + (cell & 0x3ff) * 8 + ((wy & 8) >> 1) + ((wx & 8) >> 2);
            const TileRef ref{m.map_u16(static_cast<std::uint16_t>(offset))};
            const int type = cell >> 10;
            // The tree lift also passes through class 32. The shaded lower
            // halves of the waste bridges share the skyline's palette.
            const bool scenery = (area <= 1 && ref.palette_row() == 6 && (!type || (area == 1 && type == 32))) ||
                                 (area == 2 && ref.palette_row() == 3 && (!type || (type == 1 && (wy & 8))));
            for (int k = 0; k < span; ++k) {
                const int i = y * width_ + x + k;
                if (tile[i] == Layer::Back || (scenery && tile[i] == Layer::Front)) depth_[i] = 12;
            }
            x += span;
        }
    }
    for (int i = 0; i < n; ++i) {
        if (tile[i] != Layer::Empty || depth_[i]) continue;
        bool open = false;
        cells_.clear();
        cells_.push_back(i);
        depth_[i] = 1;
        auto visit = [&](int j) {
            if (depth_[j] == 12) open = true;
            if (tile[j] == Layer::Empty && !depth_[j]) {
                depth_[j] = 1;
                cells_.push_back(j);
            }
        };
        for (std::size_t k = 0; k < cells_.size(); ++k) {
            const int j = cells_[k];
            if (j % width_) visit(j - 1);
            if ((j + 1) % width_) visit(j + 1);
            if (j >= width_) visit(j - width_);
            if (j + width_ < n) visit(j + width_);
        }
        if (open)
            for (int j : cells_) depth_[j] = 12;
    }
    // City-block distance to the covering stone. The narrow penumbra
    // separates foreground silhouettes from the brighter distant plate.
    for (int i = 0; i < n; ++i) {
        if (depth_[i] <= 1) { depth_[i] = 0; continue; }
        int d = 12;
        if (i % width_) d = std::min(d, 1 + depth_[i - 1]);
        if (i >= width_) d = std::min(d, 1 + depth_[i - width_]);
        depth_[i] = static_cast<std::uint8_t>(d);
    }
    for (int i = n - 1; i >= 0; --i) {
        if (!depth_[i]) continue;
        int d = depth_[i];
        if ((i + 1) % width_) d = std::min(d, 1 + depth_[i + 1]);
        if (i + width_ < n) d = std::min(d, 1 + depth_[i + width_]);
        depth_[i] = static_cast<std::uint8_t>(d);
    }
}

void EnhancedRenderer::draw_vista(const Scene& scene, Image& out, int level, const RenderOptions& opt) {
    // Contours read the same immutable page as lighting and depth, with a
    // separate destination. Join before shading touches the new image.
    auto contours = std::async(std::launch::async, [&] { ink4x(native_, out); });
    const auto& machine = *scene.machine;
    const auto& ds = machine.ds;
    const auto& map = layers_;
    const int area = Materials::region(level);
    const auto& plate = vistas_[area];
    const auto surface = materials.view(level);
    const int phase = ds.u16(0x31a);
    // Use the displayed DAC, including on the two black pages before a fade.
    const int peak = *std::max_element(scene.palette, scene.palette + 768);
    if (!peak) {
        contours.get();
        return;
    }
    const int intensity = std::min(256, peak * 256 / 63);
    const int hero = static_cast<std::int16_t>(ds.field(field::kX, 0)) - map.x - map.shift;
    const int margin = kPlateWidth - width_ * kScale;
    const int u0 = std::clamp(margin / 2 + (hero - 128) / 5 + ((map.back_x >> 3) & 63) - 52, 0, std::max(0, margin));
    const int v0 = (map.back_y >> 2) & 63;
    const int mask = static_cast<int>(surface.side) - 1;
    const int stride = static_cast<int>(surface.side);
    const int falloff = opt.extra && opt.dim_sides ? 1 : 0;
    const int sky = (area == 2 ? 192 : 222) * intensity / 256;
    collect_lights(scene, opt.sprites);
    map_depth(machine, area);
    contours.get();
    const auto& plane = map.pixels;
    const auto is_far = [](Layer layer) { return layer == Layer::Back; };

    auto band = [&](int first, int end) {
        for (int y = first; y < end; ++y) {
            const int sy = y + map.screen_y;
            if (sy < 0 || sy >= native_.height) continue;
            const auto* native = native_.pixels.data() + sy * native_.width;
            for (int x = 0; x < width_; ++x) {
                const int sx = x + map.screen_x;
                if (sx < 0 || sx >= native_.width) continue;
                const int i = y * width_ + x;
                const auto layer = plane[i];
                if (layer == Layer::Text) {
                    for (int j = 0; j < 4; ++j)
                        std::fill_n(out.pixels.data() + (4 * sy + j) * out.width + sx * 4, 4, native[sx]);
                    continue;
                }
                if (layer == Layer::Empty && !depth_[i]) continue;
                const Pixel origin = native[sx];
                const bool sprite = layer == Layer::Sprite;
                const bool backdrop = layer == Layer::Front && depth_[i] && !plate.pixels.empty() &&
                                      (area != 1 || blue(origin) >= red(origin));
                const bool back = is_far(layer) || layer == Layer::Empty || backdrop;
                const auto& light = lights_[i];
                const int wx = x + (is_far(layer) ? map.back_x : map.x);
                const int wy = y + (is_far(layer) ? map.back_y : map.y);
                const int l = luma(origin);
                const bool flowing = area == 0 && !sprite && blue(origin) >= red(origin) &&
                                     blue(origin) >= green(origin) &&
                                     ((blue(origin) > red(origin) + 14 && green(origin) > red(origin) && back) ||
                                      (layer == Layer::Front && water_cell(machine, wx, wy)));
                const bool paint = !plate.pixels.empty() && (back || flowing) && margin >= 0;
                // Keep props on the distant layer (torches, ladder rungs and timber)
                // distinct from the atmospheric negative space around them.
                int depth = 0;
                if (paint) {
                    const int solid = std::max(0, red(origin) - blue(origin) - 4);
                    depth = std::clamp(258 - l - solid * 5, 0, 248);
                    if (area == 2 && l < 92) depth = 250;
                    if (area == 1 && backdrop) depth = std::clamp(246 - l * 3, 84, 246);
                    if (flowing) depth = std::clamp(138 - l / 2, 64, 138);
                }
                const int transmission = flowing ? sky : sky * (172 + 7 * depth_[i]) / 256;
                auto neighbour = [&](int xx, int yy) {
                    if (xx < 0 || yy < 0 || xx >= width_ || yy >= kHeight) return layer;
                    return plane[yy * width_ + xx];
                };
                const auto top = neighbour(x, y - 1), left = neighbour(x - 1, y), right = neighbour(x + 1, y);
                const bool edge = !back && (is_far(top) || is_far(left) || is_far(right));
                const bool outline = sprite && (top != layer || left != layer || right != layer);
                // A low-frequency slope from the source drawing, plus a second
                // octave from the wrapping high-resolution material below.
                int bevel = 0;
                if (!sprite && !back && !flowing && l) {
                    const int a = sy && top == layer ? luma(native[sx - native_.width]) : l;
                    const int b = sx && left == layer ? luma(native[sx - 1]) : l;
                    const int c = sx + 1 < native_.width && right == layer ? luma(native[sx + 1]) : l;
                    bevel = std::clamp((2 * l + c - a * 2 - b) / 5, -16, 25);
                }
                const int distance = falloff * std::clamp(std::max(map.shift - x, x - map.shift - 255), 0, 24);
                const int dim = 256 - distance * distance * (72 - 2 * distance) / 144;
                const int ambient = std::min(intensity, 9 * l);
                const int diffuse = std::min(210, 66 + l);
                const int lr = light.r * diffuse / 200, lg = light.g * diffuse / 200, lb = light.b * diffuse / 200;
                const int warm = std::min(35, std::max(0, (red(origin) - blue(origin)) / 2));
                for (int j = 0; j < kScale; ++j) {
                    auto* dst = out.pixels.data() + (sy * 4 + j) * out.width + sx * 4;
                    const auto* far = paint ? plate.pixels.data() + (v0 + y * 4 + j) * kPlateWidth + u0 + x * 4 : nullptr;
                    const int ty = wy * 4 + j;
                    const auto* row = surface.samples + (ty & mask) * stride;
                    const auto* prev = surface.samples + ((ty - 1) & mask) * stride;
                    for (int k = 0; k < kScale; ++k) {
                        const auto p = dst[k];
                        const int r = red(p), g = green(p), b = blue(p);
                        Pixel c;
                        if (sprite) {
                            const int rim = outline ? (top != layer ? 4 - j : left != layer ? 4 - k : k + 1) * ambient / 24 : 0;
                            const int spill = std::clamp(265 - l, 26, 192);
                            c = rgb(r * 5 / 4 + rim / 2 + light.r * spill / 256,
                                    g * 6 / 5 + rim + light.g * spill / 256,
                                    b * 6 / 5 + rim * 3 / 2 + light.b * spill / 256);
                        } else if (back || flowing) {
                            c = rgb(r + ambient / 22, g + ambient / 18, b + ambient / 9);
                            if (far) c = mix(c, gain(far[k], transmission), depth);
                            int foam = 0;
                            if (flowing) {
                                const int n = stream(wx * 4 + k, ty, phase);
                                const int drift = std::min(255, n * n / 210);
                                foam = (drift + 20) * intensity / 326;
                                // Foam at the source shades the same film of water
                                // instead of displaying a second hard-edged tile.
                                c = mix(c, rgb(5 * intensity / 256, 46 * intensity / 256, 108 * intensity / 256), 65);
                            }
                            c = rgb(red(c) + lr + foam / 2, green(c) + lg + foam, blue(c) + lb + foam * 5 / 4);
                        } else {
                            const int tx = (wx * 4 + k) & mask;
                            const int relief = row[tx] - 128, slope = row[tx] - prev[(tx - 1) & mask];
                            const int rough = (relief + slope) * std::min(65, l) / 208;
                            const int sheen = edge && l ? (is_far(top) ? 4 - j : is_far(left) ? 4 - k : k + 1) * ambient / 28 : 0;
                            const int shade = bevel + rough;
                            c = rgb(r + warm + lr + shade + (ambient * 12 >> 8) + sheen / 2,
                                    g + lg + shade + (ambient * 13 >> 8) + warm / 3 + sheen,
                                    b + lb + shade + (ambient * 20 >> 8) + sheen * 2);
                        }
                        dst[k] = distance ? gain(c, dim) : c;
                    }
                }
            }
        }
    };
    // Bands own disjoint output rows. All edge and lighting samples read the
    // original page, so worker count and completion order cannot affect it.
    // Water and open air cost more than blank rock. Hand out short strips
    // as each lane finishes, including to the calling thread.
    std::atomic<int> next{0};
    auto shade_rows = [&] {
        constexpr int rows = 8;
        for (;;) {
            const int y = next.fetch_add(rows, std::memory_order_relaxed);
            if (y >= kHeight) return;
            band(y, std::min(y + rows, kHeight));
        }
    };
    static const auto lanes = std::clamp(std::thread::hardware_concurrency(), 1u, 6u);
    std::array<std::future<void>, 5> workers;
    for (unsigned i = 1; i < lanes; ++i)
        workers[i - 1] = std::async(std::launch::async, shade_rows);
    shade_rows();
    for (unsigned i = 1; i < lanes; ++i) workers[i - 1].get();

    if (opt.sprites) {
        refine_actors(out, intensity);
        draw_particles(out, machine, phase, intensity);
    }

    // Only shade black behind the original inventory stamps. The eighth
    // slot extends into the bottom bar, including at widescreen widths.
    const auto& slots = slot_art();
    for (int y = 0; y < 960; ++y) {
        const int sy = y + 4 * map.screen_y;
        if (sy < 0 || sy >= out.height) continue;
        const int v = y % 120;
        const bool active = y / 120 * 2 == ds.u16(0x1cb0);
        const int x0 = (width_ + map.screen_x) * 4 + 64;
        for (int x = 0; x < 128; ++x) {
            if (x + x0 < 0 || x + x0 >= out.width) continue;
            auto& p = out.pixels[sy * out.width + x + x0];
            if (p & 0x00ffffff) continue;
            p = gain(slots[(v + (active ? 120 : 0)) * 128 + x], intensity);
        }
    }
    // Offset by the CRTC shake just like the page underneath it.
    if (!panel_.pixels.empty()) {
        for (int y = 0; y < panel_.height; ++y) {
            const int sy = y + 4 * map.screen_y;
            if (sy < 0 || sy >= out.height) continue;
            for (int x = 0; x < panel_.width; ++x) {
                const int sx = (width_ + map.screen_x) * 4 + x;
                if (sx < 0 || sx >= out.width || (x >= 64 && x < 192)) continue;
                out.pixels[sy * out.width + sx] = gain(panel_.pixels[y * kPanelWidth + x], intensity);
            }
        }
    }
    if (!sill_.pixels.empty()) {
        // The original variable-width caption occupies the middle eight
        // rows. Extend the dark centre, preserving the ornamental ends.
        const int extra = width_ * 4 - 1024;
        for (int y = 0; y < sill_.height; ++y) {
            const int sy = y + (kHeight + map.screen_y) * 4;
            if (sy < 0 || sy >= out.height) continue;
            for (int x = 0; x < out.width; ++x) {
                const int sx = x + map.screen_x * 4;
                if (sx < 0 || sx >= out.width) continue;
                if (x >= 1088 + extra && x < 1216 + extra) continue;
                if (x >= 256 && x < 768 + extra && y >= 16 && y < 48) continue;
                const int u = x < 256 ? x : x < 768 + extra ? 256 + (x - 256) * 512 / (512 + extra) : x - extra;
                out.pixels[sy * out.width + sx] = gain(sill_.pixels[y * sill_.width + u], intensity);
            }
        }
    }
}

void EnhancedRenderer::draw_particles(Image& out, const Machine& m, int phase, int intensity) const {
    const auto& map = layers_;
    auto glow = [&](int x, int y, int radius, int power, int r, int g, int b, bool distant) {
        const int r2 = radius * radius;
        for (int dy = -radius; dy <= radius; ++dy) {
            const int py = y + dy, sy = py + 4 * map.screen_y;
            if (py < 0 || py >= 4 * kHeight || sy < 0 || sy >= out.height) continue;
            for (int dx = -radius; dx <= radius; ++dx) {
                const int px = x + dx, sx = px + 4 * map.screen_x;
                const int q = r2 - dx * dx - dy * dy;
                if (q <= 0 || px < 0 || px >= 4 * width_ || sx < 0 || sx >= out.width) continue;
                const auto layer = map.pixels[py / 4 * width_ + px / 4];
                if (layer != Layer::Back && (distant || layer != Layer::Front)) continue;
                auto& p = out.pixels[sy * out.width + sx];
                const int t = q * 256 / r2;
                const int add = ((t * t >> 8) * power >> 8) * intensity >> 8;
                p = rgb(red(p) + (r * add >> 8), green(p) + (g * add >> 8), blue(p) + (b * add >> 8));
            }
        }
    };
    // Dust moves with the displayed page's iteration counter. Pauses, extra
    // presents and loading an earlier checkpoint keep the specks registered.
    for (unsigned i = 0; i < 220; ++i) {
        const auto seed = noise(i + 163);
        const int age = (phase + (seed & 255)) & 255;
        const int x = (int(seed >> 14) + age / 4) % (width_ * 4);
        const int y = (int(seed & 65535) - age * int(1 + (i & 1))) % (kHeight * 4);
        glow(x, y, 2 + int(i % 4), std::min(age, 255 - age), 130, 208, 255, true);
    }
    // Spray at the foot of a fall follows the collision surface, even when
    // the pool is cropped by the current camera or crossed by a moving actor.
    if (m.ds.u16(ds_addr::kLevelDescriptor + 0x25) == 0xb7) {
        for (int y = 16 - (map.y & 15); y < kHeight; y += 16) {
            for (int x = 0; x < width_; x += 3) {
                const int wx = x + map.x, wy = y + map.y;
                if (!water_cell(m, wx, wy - 1) || !m.pixel_class(static_cast<std::uint16_t>(wx), static_cast<std::uint16_t>(wy))) continue;
                const unsigned seed = noise(wx);
                const int t = int((phase + seed) & 15);
                const int px = x * 4 + int(seed % 11) - 5;
                glow(px, 4 * y - 3, 22 + int(seed % 14), 44, 134, 203, 255, false);
                glow(px + t - 8, 4 * y - t * (16 - t) / 2, 5, 104, 165, 216, 255, false);
            }
        }
    }
    for (const auto& source : sources_) {
        const auto& fire = source.warm;
        if (fire.energy < 65) continue;
        const int x = 4 * fire.x / fire.energy, y = 4 * fire.y / fire.energy;
        const int f = std::min(86, fire.energy / 7);
        glow(x, y, 55, f, 255, 108, 14, false);
        for (unsigned i = 0; i < 8; ++i) {
            const auto seed = noise(i + x * 29);
            const int t = (phase + (seed & 63)) & 63;
            const int px = x + (int(seed >> 27) - 16) * (t + 12) / 26;
            glow(px, y - t * 2, 2 + int(i % 3), (64 - t) * f / 30, 255, 156, 43, false);
        }
    }
    for (const auto& burst : bursts_) {
        const bool blast = burst.type == 4;
        const int origin_x = (burst.x - map.x) * 4, origin_y = (burst.y - map.y) * 4;
        const int age = burst.age;
        const int length = blast ? 17 : 4;
        if (age >= length) continue;
        if (flashes) glow(origin_x, origin_y, blast ? 156 : 68, (length - age) * 150 / length, 255, 127, 54, false);
        for (unsigned i = 0; i < (blast ? 90u : 21u); ++i) {
            const auto seed = noise(i + burst.x * 11 + burst.y * 17);
            const int vx = int(seed & 63) - 32;
            const int vy = int((seed >> 8) & 63) - (blast ? 43 : 32);
            const int power = (length - age) * (flashes ? 230 : 90) / length;
            const int t = age + 1;
            for (int k = 0; k < 5; ++k) {
                const int x = origin_x + vx * (8 * t - k) / 12;
                const int y = origin_y + vy * (8 * t - k) / 12 + t * t / 2;
                if (x < 0 || y < 0 || x >= width_ * 4 || y >= kHeight * 4) continue;
                if (m.pixel_class(static_cast<std::uint16_t>(map.x + x / 4), static_cast<std::uint16_t>(map.y + y / 4))) continue;
                glow(x, y, 2 + int(i & 3), power * (5 - k) / 5, 255, 152, 46, false);
            }
        }
    }
}

}  // namespace bt
