// Exercise the page-to-mesh boundary without requiring a window or GPU.
#include "render/relief_renderer.h"

#include <algorithm>
#include <cstdio>

namespace {
int failures = 0;
void check(bool ok, const char* message, int level) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %02X: %s\n", level, message);
        ++failures;
    }
}
}

int main(int argc, char** argv) {
    const std::filesystem::path data = argc > 1 ? argv[1] : "";
    const auto exe = data.parent_path() / "BTHORNE.EXE";
    if (!exists(data) || !exists(exe)) return 77;
    bt::Archive archive(data);
    bt::Renderer base(archive);
    bt::ReliefRenderer pass(base);
    for (int level : {0xc0,0xc1,0xc2,0xc3,0xc4,0xcc,0xcd,0xce,0xcf,0xda,0xdb,0xdc,0xdd,
                      0xec,0xed,0xee,0xef,0xf0}) {
        bt::Game game(archive, exe);
        game.boot();
        game.start_level(level);
        for (int t = 0; t < 80; ++t) game.tick();
        for (int extra : {0, bt::kWideExtra}) {
            bt::RenderOptions opt;
            opt.extra = extra;
            bt::Image before, after;
            base.render_screen(game, before, opt);
            pass.prepare(game.display(), level, opt, true);
            const auto& draw = pass.frame();
            const auto& c = draw.constants;
            check(draw.changed && !draw.room.vertices.empty(), "room cache miss", level);
            check(c.width == 256 + 2 * extra && c.height == 224 && c.view_width == before.width,
                  "attachment sizes", level);
            check(draw.tags.size() == draw.tiles.pixels.size() && draw.tags.size() == draw.page.pixels.size(),
                  "mask coverage", level);
            check(c.region >= 0 && c.region < 4 && c.lights <= 16, "material or light bounds", level);
            const auto water = std::count_if(draw.tags.begin(), draw.tags.end(),
                    [](auto m) { return ((m >> 16) & 255) == 2; });
            if (level == 0xc1) {
                check(water > 6000, "waterfall not joined", level);
                check(!draw.actors.vertices.empty(), "missing player", level);
                check(std::any_of(draw.tags.begin(), draw.tags.end(), [](auto m) { return m >> 24; }),
                      "source actor mask", level);
            }
            if (c.region != 0) check(!water, "water on dry map", level);
            auto mask = draw.tags;
            pass.prepare(game.display(), level, opt, false);
            check(!draw.changed && draw.tags == mask, "held page changed", level);
            check(!c.red && !c.green && !c.blue, "flash suppression", level);
            base.render_screen(game, after, opt);
            check(before.pixels == after.pixels, "classic output changed", level);
        }
    }
    // Same camera and level, different door geometry.
    bt::Game breach(archive, exe);
    breach.boot();
    breach.load_level(0xc1, 856, 396);
    bool rebuilt = false;
    unsigned initial = 0;
    for (int t = 0; t <= 178; ++t) {
        if (t == 40) {
            auto& ds = breach.machine().ds;
            ds.set_u16(0x1cb0, 0);
            ds.set_u16(0x1cb2, 5);
        }
        breach.set_input(t >= 40 && t <= 43 ? 0x800 : 0);
        breach.tick();
        if (t < 35) continue;
        const auto scene = breach.display();
        pass.prepare(scene, 0xc1, {}, true);
        const auto cell = scene.machine->cell(62, 19);
        if (t == 35) initial = cell;
        if (initial != cell && pass.frame().changed) rebuilt = true;
    }
    check(rebuilt, "breach did not rebuild the room", 0xc1);
    return failures ? 1 : 0;
}
