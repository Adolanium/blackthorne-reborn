#include "render/enhanced.h"

#include <algorithm>

namespace bt {
namespace {

constexpr int kHeight = Renderer::kHeight;
// These are actor types, independent of the sample bank or mute settings.
// The muzzle and the hit are separate actors, including when firing backwards.
constexpr int kExplosion = 0x04, kMuzzle = 0x05, kHit = 0x06, kHover = 0x19;

int red(std::uint32_t c) { return (c >> 16) & 255; }
int green(std::uint32_t c) { return (c >> 8) & 255; }
int blue(std::uint32_t c) { return c & 255; }
int value(std::uint32_t c) { return (red(c) + 2 * green(c) + blue(c)) / 4; }
std::uint32_t rgb(int r, int g, int b) {
    return 0xff000000u | (std::clamp(r, 0, 255) << 16) | (std::clamp(g, 0, 255) << 8) | std::clamp(b, 0, 255);
}

// Keep the HUD, dialogue and non-gameplay pages on exact native pixel boundaries.
void double_pixels(const Image& src, Image& out) {
    out.resize(2 * src.width, 2 * src.height);
    for (int y = 0; y < src.height; ++y) {
        const auto* in = src.pixels.data() + y * src.width;
        auto* row = out.pixels.data() + 2 * y * out.width;
        for (int x = 0; x < src.width; ++x) row[2 * x] = row[2 * x + 1] = in[x];
        std::copy_n(row, out.width, row + out.width);
    }
}

// The VM adds a tint to the whole palette for an explosion. Work on a
// private copy of the displayed colours, which can be one palette cycle
// behind the base table. Fades and menus use subtractive tinting.
void remove_flash(Scene& scene, std::array<std::uint8_t, 768>& filtered) {
    const auto& ds = scene.machine->ds;
    if (ds.u16(0x326) & 0x80) return;
    const auto* base = ds.raw() + 0x4A12;
    for (int component = 0; component < 3; ++component) {
        const int delta = std::max(0, scene.palette[component] - base[component]);
        for (int i = component; i < 768; i += 3) {
            int value = std::max(0, scene.palette[i] - delta);
            // Addition clips at 63. Recover lost highlight detail from the
            // base colour only when it could have produced this clipped value.
            if (scene.palette[i] == 63 && base[i] >= value) value = base[i];
            filtered[i] = static_cast<std::uint8_t>(value);
        }
    }
    scene.palette = filtered.data();
}

template<class F>
void actors(const DataSegment& ds, F visit) {
    const int end = std::min<int>(ds.u16(ds_addr::kActorEnd), 0x28);
    for (int s = 0; s < end; s += 2) {
        if (!ds.field(field::kScriptSeg, s) || (ds.field(field::kFlags, s) & 0x200)) continue;
        visit(s, ds.field(field::kType, s), static_cast<std::int16_t>(ds.field(field::kX, s)),
              static_cast<std::int16_t>(ds.field(field::kY, s)));
    }
}

}  // namespace

void EnhancedRenderer::reset() {
    previous_.fill(0);
    bursts_.clear();
    level_ = -1;
}

void EnhancedRenderer::tick(const Game& game) {
    // A VM event can precede its first visible page. Follow the displayed
    // actor pool so flashes stay registered with the animation and camera.
    const DataSegment& ds = game.display().machine->ds;
    const int level = game.level_id(), cx = ds.s16(0x1B4E), cy = ds.s16(0x1B50);
    if (level != level_ || cx != room_x_ || cy != room_y_) {
        reset();
        level_ = level;
        room_x_ = cx;
        room_y_ = cy;
    }
    for (auto& burst : bursts_) ++burst.age;
    std::erase_if(bursts_, [](const Burst& b) { return b.age >= (b.type == kMuzzle ? 4 : 18); });
    std::array<int, 20> current{};
    actors(ds, [&](int slot, int type, int x, int y) {
        current[slot / 2] = type;
        if ((type == kExplosion || type == kMuzzle || type == kHit) && type != previous_[slot / 2])
            bursts_.push_back({x, y, 0, type});
    });
    previous_ = current;
}

void EnhancedRenderer::Emitter::add(int sx, int sy, int weight) {
    if (weight <= 0) return;
    x += sx * weight;
    y += sy * weight;
    energy += weight;
}

// A compact, smooth radial falloff. Iterate only the clipped light footprint.
void EnhancedRenderer::lamp(int x, int y, int radius, Light colour) {
    const int r2 = radius * radius;
    const int scale = (1 << 24) / r2;
    for (int sy = std::max(0, y - radius); sy <= std::min(kHeight - 1, y + radius); ++sy) {
        const int span = r2 - (sy - y) * (sy - y);
        auto* row = lights_.data() + sy * width_;
        for (int sx = std::max(0, x - radius); sx <= std::min(width_ - 1, x + radius); ++sx) {
            const int d = span - (sx - x) * (sx - x);
            if (d <= 0) continue;
            const int t = (d * scale) >> 16, weight = t * t;
            row[sx].r += (colour.r * weight) >> 16;
            row[sx].g += (colour.g * weight) >> 16;
            row[sx].b += (colour.b * weight) >> 16;
        }
    }
}

void EnhancedRenderer::collect_lights(const Scene& scene, bool sprites) {
    lights_.assign(layers_.pixels.size(), {});
    // Integrate bright amber and cyan on the map. Subtract the current black
    // point so a full-palette explosion tint cannot turn the room into lights.
    // Sprites (including the actor's clothing) do not drive surface emission.
    const int r0 = scene.palette[0] * 255 / 63;
    const int g0 = scene.palette[1] * 255 / 63;
    const int b0 = scene.palette[2] * 255 / 63;
    const int cols = (width_ + 15) / 16;
    sources_.assign(cols * ((kHeight + 15) / 16), {});
    for (int y = 0; y < kHeight; ++y) {
        const int sy = y + layers_.screen_y;
        if (sy < 0 || sy >= native_.height) continue;
        for (int x = 0; x < width_; ++x) {
            const int sx = x + layers_.screen_x;
            if (sx < 0 || sx >= native_.width) continue;
            const auto layer = layers_.pixels[y * width_ + x];
            if (layer == Layer::Text || layer == Layer::Empty || layer == Layer::Sprite) continue;
            const auto c = native_.pixels[sy * native_.width + sx];
            const int r = red(c) - r0, g = green(c) - g0, b = blue(c) - b0;
            if (r <= 203 && b <= 148) continue;
            auto& cell = sources_[(y / 16) * cols + x / 16];
            if (r > 203) cell.warm.add(x, y, std::min({r - 203, g - 64, g - b - 78, r - g - 28}));
            if (b > 148) cell.cool.add(x, y, std::min({b - 148, g - r - 62, b - g - 36}));
        }
    }
    for (const auto& cell : sources_) {
        const auto& w = cell.warm;
        if (w.energy > 12) {
            const int x = w.x / w.energy, y = w.y / w.energy, power = std::min(104, w.energy / 5);
            lamp(x, y, 58, {power, power / 3, power / 20});
            lamp(x, y, 20, {power, power * 2 / 3, power / 6});
        }
        const auto& c = cell.cool;
        if (c.energy > 24) {
            const int power = std::min(34, c.energy / 15);
            lamp(c.x / c.energy, c.y / c.energy, 38, {power / 12, power / 2, power});
        }
    }
    if (!sprites) return;

    const Machine& m = *scene.machine;
    actors(m.ds, [&](int slot, int type, int wx, int wy) {
        const int x = wx - layers_.x, y = wy - layers_.y;
        if (type == kHover) lamp(x, y, 21, {12, 32, 38});
        // Project a short contact shadow only beneath a visible, grounded
        // actor. Do not paint the wall behind a jump or a climb.
        const int bottom = static_cast<std::int16_t>(m.ds.field(field::kBottom, slot));
        if (bottom - wy < 12 || bottom - wy > 40 || x < 0 || x >= width_) return;
        const int floor = bottom + 1 - layers_.y;
        if (floor < 5 || floor >= kHeight || !m.pixel_class(static_cast<std::uint16_t>(wx), static_cast<std::uint16_t>(bottom + 1))) return;
        bool visible = false;
        for (int col = std::max(0, x - 8); col < std::min(width_, x + 9); ++col)
            if (layers_.pixels[(floor - 5) * width_ + col] == Layer::Sprite) visible = true;
        if (!visible) return;
        for (int row = floor; row < std::min(kHeight, floor + 3); ++row)
            for (int col = std::max(x - 12, 0); col < std::min(width_, x + 13); ++col) {
                const int i = row * width_ + col;
                if (layers_.pixels[i] != Layer::Front && layers_.pixels[i] != Layer::FrontCover) continue;
                const int shadow = std::max(0, 144 - (col - x) * (col - x) - 48 * (row - floor)) / 2;
                auto& light = lights_[i];
                light.r -= shadow;
                light.g -= shadow;
                light.b -= shadow;
            }
    });
    if (!flashes) return;
    for (const auto& b : bursts_) {
        const bool blast = b.type == kExplosion;
        const int duration = blast ? 9 : 4;
        if (b.age >= duration) continue;
        const int power = (duration - b.age) * (blast ? 24 : b.type == kMuzzle ? 38 : 16);
        const int x = b.x - layers_.x, y = b.y - layers_.y;
        lamp(x, y, blast ? 80 : b.type == kMuzzle ? 52 : 24, {power, power / 2, power / 7});
        lamp(x, y, blast ? 23 : 11, {power, power * 4 / 5, power / 2});
    }
}

void EnhancedRenderer::shade(Image& out, int level) {
    const auto surface = materials.view(level);
    // The palette repeats across the page. Cache the grade before per-pixel
    // lighting, checking the full colour and plane on each lookup.
    struct Entry {
        std::uint32_t key;
        Materials::Surface::Grade grade;
    };
    std::array<Entry, 1024> cache{};
    const int pitch = native_.width;
    for (int y = 0; y < kHeight; ++y) {
        const int sy = y + layers_.screen_y;
        if (sy < 0 || sy >= native_.height) continue;
        for (int x = 0; x < width_; ++x) {
            const int sx = x + layers_.screen_x;
            if (sx < 0 || sx >= pitch) continue;
            const int i = y * width_ + x;
            const Layer layer = layers_.pixels[i];
            if (layer == Layer::Text) continue;
            const auto* src = native_.pixels.data() + sy * pitch + sx;
            auto* dst = out.pixels.data() + 2 * (sy * out.width + sx);
            const auto& light = lights_[i];
            const int luma = value(*src);
            if (layer == Layer::Sprite || layer == Layer::Empty) {
                // A little airborne spill extends through the dark recesses.
                // Keep the animation silhouette and its brightest colours intact.
                if (!(light.r | light.g | light.b)) continue;
                const int gain = layer == Layer::Sprite ? (255 - luma) / 4 : 76;
                dst[0] = dst[1] = dst[out.width] = dst[out.width + 1] =
                    rgb(red(*src) + ((light.r * gain) >> 8), green(*src) + ((light.g * gain) >> 8),
                        blue(*src) + ((light.b * gain) >> 8));
                continue;
            }
            const bool front = layer == Layer::Front || layer == Layer::FrontCover;
            const bool cover = layer == Layer::BackCover || layer == Layer::FrontCover;
            const int wx = 2 * (x + (front ? layers_.x : layers_.back_x));
            const int wy = 2 * (y + (front ? layers_.y : layers_.back_y));
            // Read across a colour boundary only within the same plane. This
            // keeps the silhouette, text and occlusion masks pixel-exact.
            const auto above = y && sy && layers_.pixels[i - width_] == layer ? src[-pitch] : *src;
            const auto left = x && sx && layers_.pixels[i - 1] == layer ? src[-1] : *src;
            const auto below = y + 1 < kHeight && sy + 1 < native_.height && layers_.pixels[i + width_] == layer ? src[pitch] : *src;
            const auto right = x + 1 < width_ && sx + 1 < pitch && layers_.pixels[i + 1] == layer ? src[1] : *src;
            const bool lip = layer == Layer::FrontCover && y && layers_.tiles[i - width_] != Layer::FrontCover;
            const int edge = lip ? std::min(luma / 3, 24) : 0;
            const int relief = front ? std::clamp((2 * luma - value(above) - value(left)) / 9, -6, 12) : 0;
            const int gain = 76 + std::min(luma, cover ? 35 : 104);
            const int r = ((light.r * gain) >> 8) + relief + edge;
            const int g = ((light.g * gain) >> 8) + relief + edge;
            const int b = ((light.b * gain) >> 8) + relief / 2 + edge / 2;
            auto grade = [&](std::uint32_t pixel) {
                const auto key = front ? pixel ^ 0x80000000u : pixel;
                auto& entry = cache[(key * 0x9E3779B9u) >> 22];
                if (entry.key != key) entry = {key, surface.grade(pixel, front)};
                auto c = entry.grade;
                c.r = std::clamp(c.r + r, 0, 255);
                c.g = std::clamp(c.g + g, 0, 255);
                c.b = std::clamp(c.b + b, 0, 255);
                c.weight = std::min(c.weight, 2 * (255 - std::max({c.r, c.g, c.b})));
                return c;
            };
            const auto centre = grade(*src);
            const bool corner = above != below && left != right;
            auto paint = [&](int dx, int dy, std::uint32_t a, std::uint32_t b0) {
                const auto c = corner && a == b0 && a != *src ? grade(a) : centre;
                return surface.detail(c, wx + dx, wy + dy);
            };
            dst[0] = paint(0, 0, above, left);
            dst[1] = paint(1, 0, above, right);
            dst[out.width] = paint(0, 1, below, left);
            dst[out.width + 1] = paint(1, 1, below, right);
        }
    }
}

void EnhancedRenderer::dim_sides(Image& out) const {
    // Smoothly reach the original 5/8 brightness over 24 native pixels on
    // the inactive side. Neither the playable room nor the HUD is darkened.
    constexpr int span = 48;
    const int first = 2 * (layers_.screen_x + layers_.shift);
    const int last = first + 2 * Renderer::kWidth - 1;
    const int y0 = std::max(0, 2 * layers_.screen_y);
    const int y1 = std::min(out.height, 2 * (layers_.screen_y + kHeight));
    for (int x = std::max(0, 2 * layers_.screen_x); x < std::min(out.width, 2 * (layers_.screen_x + width_)); ++x) {
        if (x >= first && x <= last) continue;
        const int d = std::min(span, x < first ? first - x : x - last);
        const unsigned gain = 256 - 96 * d * d * (3 * span - 2 * d) / (span * span * span);
        for (int y = y0; y < y1; ++y) {
            auto& c = out.pixels[y * out.width + x];
            c = 0xFF000000u | ((((c & 0xFF00FFu) * gain) >> 8) & 0xFF00FFu) | ((((c & 0xFF00u) * gain) >> 8) & 0xFF00u);
        }
    }
}

void EnhancedRenderer::draw_dust(Image& out, const Machine& m) {
    for (const auto& hit : bursts_) {
        if (hit.type == kMuzzle) continue;
        const int count = hit.type == kExplosion ? 18 : 5;
        for (int n = 0; n < count; ++n) {
            const int age = hit.age - n % 3;
            if (age < 0 || age >= 11 + n % 6) continue;
            // Fixed trajectories in half pixels. Dust loses speed and falls
            // back to the surface, independent of presentation refresh rate.
            const int vx = (n * 19 % 13) - 6, vy = 2 + n * 7 % 8;
            const int wx = 2 * hit.x + vx * age * (32 - age) / 32;
            const int wy = 2 * hit.y - vy * age + (age * age) / 2;
            const int x = wx - 2 * layers_.x, y = wy - 2 * layers_.y;
            if (x < 0 || x >= width_ * 2 || y < 0 || y >= kHeight * 2) continue;
            const Layer layer = layers_.pixels[(y / 2) * width_ + x / 2];
            if (layer != Layer::Back && layer != Layer::Front) continue;
            if (m.pixel_class(static_cast<std::uint16_t>(wx / 2), static_cast<std::uint16_t>(wy / 2))) continue;
            const int sx = x + 2 * layers_.screen_x, sy = y + 2 * layers_.screen_y;
            if (sx < 0 || sx >= out.width || sy < 0 || sy >= out.height) continue;
            auto& c = out.pixels[sy * out.width + sx];
            const int power = (16 - age) * (age < 4 && flashes ? 12 : 5);
            c = rgb(red(c) + power, green(c) + 2 * power / 3, blue(c) + power / 3);
        }
    }
}

void EnhancedRenderer::render_screen(const Game& game, Image& out, const RenderOptions& opt) {
    Scene scene = game.display();
    const bool gameplay = (scene.machine->ds.u16(0x1CF6) & 1) != 0;
    std::array<std::uint8_t, 768> filtered;
    if (gameplay && !flashes) remove_flash(scene, filtered);
    auto native_opt = opt;
    if (gameplay) native_opt.dim_sides = false;
    base_.compose(scene, native_, native_opt, gameplay ? &layers_ : nullptr);
    if (vista && gameplay && Materials::region(game.level_id()) >= 0) {
        width_ = Renderer::kWidth + 2 * opt.extra;
        draw_vista(scene, out, game.level_id(), opt);
        return;
    }
    double_pixels(native_, out);
    if (!gameplay || std::all_of(scene.palette, scene.palette + 768, [](auto c) { return !c; })) return;
    width_ = Renderer::kWidth + 2 * opt.extra;
    collect_lights(scene, opt.sprites);
    shade(out, game.level_id());
    if (opt.sprites) draw_dust(out, *scene.machine);
    if (opt.extra && opt.dim_sides) dim_sides(out);
}

}  // namespace bt
