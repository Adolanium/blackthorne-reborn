#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace bt {

// One tileable luminance map per environment. The live palette supplies the
// colour, including fades, cycling water and the light from level scripts.
class Materials {
public:
    static constexpr std::array names = {"mine", "forest", "waste", "keep"};

    struct Surface {
        const std::uint8_t* samples = nullptr;
        unsigned side = 0;
        bool external = false;
        struct Tint { int r, g, b; };
        Tint near_tint{}, far_tint{};

        // Reuse one grade across the four subsamples of a flat pixel.
        struct Grade {
            std::uint32_t alpha;
            int r, g, b, weight;
        };

        Grade grade(std::uint32_t pixel, bool foreground) const {
            const int r = (pixel >> 16) & 255, g = (pixel >> 8) & 255, b = pixel & 255;
            const auto alpha = pixel & 0xFF000000u;
            if (!samples) return {alpha, r, g, b, 0};
            // Lift shadow colour while letting fades reach true black. Bring
            // out the sunlit ochre in warm midtones on the playable plane.
            const int value = (r + g * 2 + b) / 4;
            const int lift = std::min({value * 22, 256, (255 - value) * 2});
            const Tint& tint = foreground ? near_tint : far_tint;
            const int warm = foreground ? std::clamp((r - b) / 2 - 16, 0, 32) : 0;
            const int red = std::min(255, r + (((tint.r + warm) * lift) >> 8));
            const int green = std::min(255, g + (((tint.g + warm) * lift) >> 8));
            const int blue = std::min(255, b + ((tint.b * lift) >> 8));
            // Ease texture out of highlights and saturated effects. Even the
            // brightest sample then fits without clamping individual channels.
            const int headroom = 255 - std::max({red, green, blue});
            const int weight = std::min(foreground ? 224 : 88, 2 * headroom);
            return {alpha, red, green, blue, weight};
        }

        // Signed coordinates in the owning layer, two samples per map pixel.
        std::uint32_t detail(const Grade& c, int x, int y) const {
            const unsigned u = static_cast<unsigned>(x) & (side - 1);
            const unsigned v = static_cast<unsigned>(y) & (side - 1);
            const int grain = samples ? samples[v * side + u] - 128 : 0;
            const int gain = 256 + ((grain * c.weight) >> 8);
            auto channel = [gain](int value) { return static_cast<std::uint32_t>((value * gain + 128) >> 8); };
            return c.alpha | (channel(c.r) << 16) | (channel(c.g) << 8) | channel(c.b);
        }

        std::uint32_t shade(std::uint32_t pixel, int x, int y, bool foreground) const {
            return detail(grade(pixel, foreground), x, y);
        }
    };

    // A missing or invalid file falls back independently for each area.
    // Views are valid until load() is called again.
    unsigned load(const std::filesystem::path& directory);
    static int region(int level);
    Surface view(int level) const;

private:
    struct Map {
        unsigned side = 0;
        std::vector<std::uint8_t> samples;
    };
    std::array<Map, names.size()> maps_;
};

}  // namespace bt
