// btmaterials <atlas.png> <directory> [128|256|512]
// Square, equal cells in row-major order: mine, forest, waste, keep.
// Export independent wrapping detail maps so a pack can override one area.
#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "render/materials.h"

namespace {

using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

std::vector<std::uint8_t> bake(SDL_Surface* atlas, int cell, int side) {
    const int cell_size = atlas->w / 2, padding = std::max(2, cell_size / 128);
    const int span = cell_size - padding * 2;
    const SDL_Rect src{(cell % 2) * cell_size + padding, (cell / 2) * cell_size + padding, span, span};
    const int overlap = side / 8, extent = side + overlap;
    Surface tile(SDL_CreateSurface(extent, extent, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!tile || !SDL_BlitSurfaceScaled(atlas, &src, tile.get(), nullptr, SDL_SCALEMODE_LINEAR))
        throw std::runtime_error(SDL_GetError());

    auto sample = [&](int x, int y) {
        const auto* p = static_cast<const std::uint8_t*>(tile->pixels) + y * tile->pitch + x * 4;
        if (p[3] != 255) throw std::runtime_error("Material cells must be opaque");
        return (54 * p[0] + 183 * p[1] + 19 * p[2]) / 256.0;
    };
    // Blend opposite strips in both axes, including their shared corners.
    // The padding discarded above prevents neighbouring cells bleeding in.
    auto blend = [overlap](int pos, double tail, double head) {
        const double t = static_cast<double>(pos) / (overlap - 1);
        return tail + (head - tail) * t * t * (3 - 2 * t);
    };
    std::vector<double> values;
    values.reserve(side * side);
    double sum = 0, squares = 0;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            auto row = [&](int j) {
                return x < overlap ? blend(x, sample(x + side, j), sample(x, j)) : sample(x, j);
            };
            const double value = y < overlap ? blend(y, row(y + side), row(y)) : row(y);
            values.push_back(value);
            sum += value;
            squares += value * value;
        }
    }
    // Centre around neutral gain. Limit amplification on flat material.
    const double mean = sum / (side * side);
    const double gain = 42 / std::sqrt(std::max(144.0, squares / (side * side) - mean * mean));
    std::vector<std::uint8_t> result;
    result.reserve(values.size());
    for (double value : values)
        result.push_back(static_cast<std::uint8_t>(std::clamp(std::lround(128 + gain * (value - mean)), 16L, 240L)));
    return result;
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3 || argc > 4) throw std::runtime_error("Usage: btmaterials <atlas.png> <directory> [128|256|512]");
    const std::string size = argc == 4 ? argv[3] : "256";
    if (size != "128" && size != "256" && size != "512") throw std::runtime_error("Expected 128, 256 or 512");
    const int side = std::stoi(size);
    Surface atlas(SDL_LoadPNG(argv[1]), SDL_DestroySurface);
    if (!atlas || !SDL_SetSurfaceBlendMode(atlas.get(), SDL_BLENDMODE_NONE)) throw std::runtime_error(SDL_GetError());
    if (atlas->w != atlas->h || atlas->w % 2 || atlas->w < 256)
        throw std::runtime_error("Expected an even square atlas at least 256 pixels across");

    const std::filesystem::path directory = argv[2];
    const char header[] = {'B', 'T', 'M', '1', static_cast<char>(std::countr_zero(static_cast<unsigned>(side))), 0, 0, 0};
    std::array<std::vector<std::uint8_t>, bt::Materials::names.size()> maps;
    for (std::size_t i = 0; i < maps.size(); ++i) maps[i] = bake(atlas.get(), static_cast<int>(i), side);
    std::filesystem::create_directories(directory);
    for (std::size_t i = 0; i < maps.size(); ++i) {
        const auto name = std::string(bt::Materials::names[i]) + ".btm";
        std::ofstream out(directory / name, std::ios::binary);
        out.write(header, sizeof(header));
        out.write(reinterpret_cast<const char*>(maps[i].data()), side * side);
        out.close();
        if (!out) throw std::runtime_error("Cannot save " + name);
        std::printf("%s %dx%d\n", name.c_str(), side, side);
    }
    return 0;
} catch (const std::exception& ex) {
    std::fprintf(stderr, "%s\n", ex.what());
    return 1;
}
