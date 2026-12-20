// The optional plates must never displace the caption, current item, or actors.
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>

#include "render/enhanced.h"

namespace {
namespace fs = std::filesystem;
int failures = 0;
void check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

struct TestPack {
    fs::path folder = fs::temp_directory_path() /
        ("bt-vista-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TestPack() {
        fs::create_directory(folder);
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> bitmap(
            SDL_CreateSurface(96, 96, SDL_PIXELFORMAT_ARGB8888), SDL_DestroySurface);
        check(bitmap && SDL_FillSurfaceRect(bitmap.get(), nullptr, 0xff4298bcu), "create flat test plate");
        for (const auto* name : {"mine.bmp", "panel.bmp", "sill.bmp"})
            check(bitmap && SDL_SaveBMP(bitmap.get(), (folder / name).string().c_str()), "write test plate");
        std::ofstream(folder / "forest.bmp") << "BM";
    }
    ~TestPack() {
        std::error_code ec;
        for (const auto* name : {"mine.bmp", "panel.bmp", "sill.bmp", "forest.bmp"}) fs::remove(folder / name, ec);
        fs::remove(folder, ec);
    }
};

bool equal_rect(const bt::Image& a, const bt::Image& b, int x, int y, int w, int h) {
    for (int j = y; j < y + h; ++j) {
        const auto at = j * a.width + x;
        if (!std::equal(a.pixels.begin() + at, a.pixels.begin() + at + w, b.pixels.begin() + at)) return false;
    }
    return true;
}
}

int main(int argc, char** argv) {
    const fs::path data = argc > 1 ? argv[1] : "";
    const auto exe = data.parent_path() / "BTHORNE.EXE";
    if (!fs::exists(data) || !fs::exists(exe)) return 77;
    const bt::Archive archive(data);
    bt::Game game(archive, exe);
    bt::Renderer base(archive);
    bt::EnhancedRenderer pass(base);
    TestPack pack;
    pass.vista = true;
    game.boot();
    game.load_level(0xC1, 856, 396);
    for (int t = 0; t < 40; ++t) {
        if (t == 30) game.machine().ds.set_u16(0x2D08, 0);
        game.tick();
        pass.tick(game);
    }
    for (int extra : {0, bt::kWideExtra}) {
        bt::RenderOptions opt;
        opt.extra = extra;
        bt::Image before, after, fallback, loaded;
        base.render_screen(game, before, opt);
        check(pass.load_vistas(pack.folder / "missing") == 0, "missing pack");
        pass.render_screen(game, fallback, opt);
        check(pass.load_vistas(pack.folder) == 1, "bad region must not invalidate another plate");
        pass.render_screen(game, loaded, opt);
        pass.render_screen(game, after, opt);
        check(loaded.pixels == after.pixels, "re-present changed particle state");
        check(loaded.width == 4 * before.width && loaded.height == 4 * before.height, "wrong viewport size");
        check(!equal_rect(loaded, fallback, 0, 0, loaded.width - 256, 896), "no plate visible in playfield");
        check(!equal_rect(loaded, fallback, loaded.width - 256, 0, 64, 896), "panel failed to load");
        check(equal_rect(loaded, fallback, loaded.width - 192, 0, 128, 960), "panel clipped the inventory");
        check(equal_rect(loaded, fallback, 256, 912, 512 + 8 * extra, 32), "sill clipped the caption");
        bool text = true;
        for (int y = 0; y < 32; ++y)
            for (int x = extra * 4; x < extra * 4 + 32; ++x)
                text &= loaded.pixels[y * loaded.width + x] == before.pixels[(y / 4) * before.width + x / 4];
        check(text, "lighting changed text coverage");
        pass.load_vistas(pack.folder / "missing");
        pass.render_screen(game, after, opt);
        check(after.pixels == fallback.pixels, "unloaded pack left stale pixels");
        base.render_screen(game, after, opt);
        check(after.pixels == before.pixels, "presentation mutated classic output");
    }
    return failures ? 1 : 0;
}
