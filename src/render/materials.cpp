#include "render/materials.h"

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace bt {
namespace {

struct Region {
    int first, last;
    Materials::Surface::Tint near_tint, far_tint;
};

// Ranges follow the four gameplay tilesets. Interludes and the title use
// their own palettes and do not take the grade.
constexpr Region regions[] = {
    {0xC0, 0xC4, {22, 10, 22}, {10, 14, 33}},  // warm earth, blue recesses
    {0xCC, 0xCF, {12, 20, 11}, { 4, 18, 21}},  // wet bark, cool canopy
    {0xDA, 0xDD, {24, 14,  5}, {17, 12, 21}},  // sandstone, violet shade
    {0xEC, 0xF0, {16, 12, 24}, {10, 11, 26}},  // dressed stone, slate
};
static_assert(std::size(regions) == Materials::names.size());

// Periodic value noise in a 256 x 256 lattice. Stretch its cells along the
// grain so the built-in surfaces keep their character without a pack.
int grain(unsigned x, unsigned y, unsigned w, unsigned h) {
    auto node = [](unsigned a, unsigned b) {
        unsigned v = (a & 255) * 0x9E3779B9u + (b & 255) * 0x85EBCA6Bu;
        v = (v ^ (v >> 16)) * 0x7FEB352Du;
        return static_cast<int>(v >> 24) - 128;
    };
    const unsigned a = x & ~(w - 1), b = y & ~(h - 1);
    auto row = [&](unsigned j) {
        const int l = node(a, j), r = node(a + w, j);
        return l + (r - l) * static_cast<int>(x - a) / static_cast<int>(w);
    };
    const int top = row(b);
    return top + (row(b + h) - top) * static_cast<int>(y - b) / static_cast<int>(h);
}

const std::vector<std::uint8_t>& built_in(std::size_t region) {
    static const auto surfaces = [] {
        std::array<std::vector<std::uint8_t>, Materials::names.size()> result;
        for (auto& pixels : result) pixels.reserve(256 * 256);
        for (unsigned y = 0; y < 256; ++y) {
            for (unsigned x = 0; x < 256; ++x) {
                const int chips = grain(x, y, 2, 2) / 5;
                const int drift = grain(x, y, 32, 32) / 16;
                const unsigned row = y / 32;
                const unsigned offset = x + (row % 2) * 32;
                const bool joint = (y % 32 == 0 || offset % 64 == 0);
                const int relief[] = {
                    grain(x, x + y, 16, 8) / 2 + drift,             // fractured rock
                    grain(x + drift, y, 4, 32) / 2,                 // bark
                    grain(x, y + drift, 32, 4) / 2,                 // strata
                    joint ? -62 : grain(offset, y, 16, 16) / 3,     // stonework
                };
                for (std::size_t i = 0; i < result.size(); ++i)
                    result[i].push_back(static_cast<std::uint8_t>(128 + relief[i] + chips));
            }
        }
        return result;
    }();
    return surfaces[region];
}

}  // namespace

unsigned Materials::load(const std::filesystem::path& directory) {
    unsigned loaded = 0;
    for (std::size_t i = 0; i < maps_.size(); ++i) {
        Map& map = maps_[i];
        map = {};
        if (directory.empty()) continue;
        std::ifstream file(directory / (std::string(names[i]) + ".btm"), std::ios::binary);
        // BTM1, log2(side), three reserved zero bytes, then side² luma bytes.
        char header[8];
        if (!file.read(header, sizeof(header)) || std::string_view(header, 4) != "BTM1" ||
            header[4] < 7 || header[4] > 9 || header[5] || header[6] || header[7]) continue;
        const unsigned side = 1u << header[4];
        std::vector<std::uint8_t> pixels(side * side);
        if (!file.read(reinterpret_cast<char*>(pixels.data()), side * side) || file.peek() != EOF) continue;
        map = {side, std::move(pixels)};
        ++loaded;
    }
    if (loaded < maps_.size()) built_in(0);  // Keep fallback generation off the first frame.
    return loaded;
}

int Materials::region(int level) {
    for (std::size_t i = 0; i < std::size(regions); ++i)
        if (level >= regions[i].first && level <= regions[i].last) return static_cast<int>(i);
    return -1;
}

Materials::Surface Materials::view(int level) const {
    const int i = region(level);
    if (i >= 0) {
        const Map& map = maps_[i];
        const bool external = map.side != 0;
        const auto& pixels = external ? map.samples : built_in(i);
        return {pixels.data(), external ? map.side : 256, external, regions[i].near_tint, regions[i].far_tint};
    }
    return {};
}

}  // namespace bt
