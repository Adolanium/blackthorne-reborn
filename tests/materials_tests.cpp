#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "render/materials.h"

namespace {

int failures = 0;
void check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

// A bright top-left sample and dark bottom-right make wrapping observable.
void fixture(const std::filesystem::path& path, unsigned log_side, int extra = 0) {
    std::ofstream out(path, std::ios::binary);
    out.write("BTM1", 4);
    out.put(static_cast<char>(log_side));
    out.write("\0\0\0", 3);
    if (log_side > 9) return;
    std::string bytes((1 << (2 * log_side)) + extra, static_cast<char>(128));
    bytes.front() = static_cast<char>(255);
    bytes.back() = 0;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

}  // namespace

int main() {
    constexpr std::uint32_t grey = 0xFF605040;
    bt::Materials materials;
    const auto fallback = materials.view(0xC1).shade(grey, 0, 0, true);
    for (int id : {0xC0, 0xC4, 0xCC, 0xCF, 0xDA, 0xDD, 0xEC, 0xF0}) {
        const auto surface = materials.view(id);
        check(surface.samples && !surface.external, "built-in coverage at the ends of each range");
        check(surface.shade(0xFF000000, 42, 24, true) == 0xFF000000, "black fade");
        check(surface.shade(grey, 31, 35, false) != surface.shade(grey, 31, 35, true), "depth grades");
    }
    for (int id : {0x7B, 0xC5, 0xD0, 0xDE, 0x15B, -1})
        check(materials.view(id).shade(grey, 2, 3, true) == grey, "non-gameplay colours");

    const auto dir = std::filesystem::temp_directory_path() /
                     ("btmaterials-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!std::filesystem::create_directory(dir)) return 1;
    fixture(dir / "mine.btm", 7);
    fixture(dir / "forest.btm", 8, -1);
    fixture(dir / "waste.btm", 9, 1);
    fixture(dir / "keep.btm", 255);
    check(materials.load(dir) == 1, "reject truncated, trailing and invalid sizes independently");
    for (unsigned k : {7u, 8u, 9u}) {
        fixture(dir / "mine.btm", k);
        check(materials.load(dir) == 1, "accept each resolution");
        const auto mine = materials.view(0xC1);
        const int side = 1 << k;
        check(mine.external && !materials.view(0xCC).external, "independent pack fallback");
        const auto dark = mine.shade(grey, side - 1, side - 1, true);
        check(mine.shade(grey, -1, -1, true) == dark, "negative world coordinates wrap");
        check(mine.shade(grey, side, 0, true) == mine.shade(grey, 0, 0, true), "positive world coordinates wrap");
        check(mine.shade(grey, 0, 0, true) > dark, "imported relief is applied");
        check(mine.shade(0xFFFFFFFF, 0, 0, true) == 0xFFFFFFFF, "bright highlights saturate");
    }
    for (auto name : bt::Materials::names) std::filesystem::remove(dir / (std::string(name) + ".btm"));
    std::filesystem::remove(dir);
    check(materials.load(dir) == 0 && materials.view(0xC1).shade(grey, 0, 0, true) == fallback,
          "uninstalled pack returns to the built-in material");
    return failures ? 1 : 0;
}
