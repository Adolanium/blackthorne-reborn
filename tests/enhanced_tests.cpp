// Exercise the presentation pass on a displayed page, independent of SDL.
#include <algorithm>
#include <cstdio>
#include <filesystem>

#include "render/enhanced.h"

namespace {

int failures = 0;

void check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

bool doubled(const bt::Image& native, const bt::Image& enhanced, int x, int y, int w, int h) {
    if (enhanced.width != native.width * 2 || enhanced.height != native.height * 2) return false;
    for (int j = 2 * y; j < 2 * (y + h); ++j)
        for (int i = 2 * x; i < 2 * (x + w); ++i)
            if (native.pixels[(j / 2) * native.width + i / 2] != enhanced.pixels[j * enhanced.width + i]) return false;
    return true;
}

void check_page(bt::Game& game, const bt::Renderer& renderer, bt::EnhancedRenderer& pass, int extra) {
    bt::RenderOptions opt;
    opt.extra = extra;
    bt::Image a, b, again;
    renderer.render_screen(game, a, opt);
    pass.render_screen(game, b, opt);
    pass.render_screen(game, again, opt);
    check(b.pixels == again.pixels, "presenting twice advanced the effects");
    renderer.render_screen(game, again, opt);
    check(a.pixels == again.pixels, "rendering the enhanced page changed the reference page");
    if (!(game.display().machine->ds.u16(0x1CF6) & 1)) {
        check(doubled(a, b, 0, 0, a.width, a.height), "changed a non-gameplay page");
        return;
    }
    check(!doubled(a, b, 0, 0, a.width - 64, 224), "gameplay page has no material coverage");
    check(doubled(a, b, a.width - 64, 0, 64, 224), "lighting bled into the inventory");
    check(doubled(a, b, 0, 224, a.width, 16), "lighting bled into the bottom bar");
    check(game.display().machine->ds.u16(0x2D08) == 0 && doubled(a, b, extra, 0, 8, 8),
          "a text cell inherited the material behind it");
    if (extra) {
        opt.dim_sides = false;
        pass.render_screen(game, again, opt);
        bool quiet = false;
        for (int y = 0; y < b.height; ++y) {
            const auto i = y * b.width + 2 * extra;
            check(std::equal(b.pixels.begin() + i - 1, b.pixels.begin() + i + 513, again.pixels.begin() + i - 1),
                  "widescreen dimming has a hard edge or darkens the active room");
            quiet |= b.pixels[i - 60] != again.pixels[i - 60];
        }
        check(quiet, "inactive columns were left at full brightness");
    }
}

void check_flash_option(bt::Game& game, const bt::Renderer& renderer, bt::EnhancedRenderer& pass) {
    game.boot();
    game.vm().events().clear();
    game.load_level(0xC1, 856, 396);
    pass.reset();
    bt::RenderOptions opt;
    opt.shake = false;
    for (int t = 0; t <= 215; ++t) {
        if (t == 40) {
            game.machine().ds.set_u16(0x1CB0, 0);
            game.machine().ds.set_u16(0x1CB2, 5);
        }
        game.set_input(t >= 40 && t < 44 ? bt::Game::kUseItem : t == 211 ? bt::Game::kEscape : 0);
        game.tick();
        game.vm().events().clear();
        pass.tick(game);
        if (t != 1 && t != 168 && t != 215) continue;
        const auto dac = game.machine().dac;
        bt::Image normal, quiet, reference;
        pass.render_screen(game, normal, opt);
        pass.flashes = false;
        pass.render_screen(game, quiet, opt);
        pass.flashes = true;
        check(game.machine().dac == dac, "changing flash settings modified the game's palette");
        if (t == 168) {
            // The last line of the HUD contains palette entry zero, far from
            // the local blast. It is lifted by the original additive tint.
            auto scene = game.display();
            scene.palette = scene.machine->ds.raw() + 0x4A12;
            renderer.render_screen(scene, reference, opt);
            check(normal.pixels.back() != quiet.pixels.back(), "the full-screen explosion tint was not suppressed");
            check(quiet.pixels.back() == reference.pixels.back(), "the unlit black point was not restored");
        } else {
            check(normal.pixels == quiet.pixels, "disabling flashes changed a fade or menu");
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path data = argc > 1 ? argv[1] : "";
    const auto exe = data.parent_path() / "BTHORNE.EXE";
    if (!std::filesystem::exists(data) || !std::filesystem::exists(exe)) return 77;
    const bt::Archive archive(data);
    bt::Game game(archive, exe);
    const bt::Renderer renderer(archive);
    bt::EnhancedRenderer pass(renderer);
    pass.materials.load({});
    game.boot();
    check_page(game, renderer, pass, 0);
    game.load_level(0xC1, 856, 396);
    for (int t = 0; t <= 55; ++t) {
        if (t == 30) game.machine().ds.set_u16(0x2D08, 0);  // opaque glyph in an otherwise unoccupied cell
        game.set_input(t >= 40 && t < 44 ? bt::Game::kFire : 0);
        game.tick();
        game.vm().events().clear();  // the display must work even with no audio
        pass.tick(game);
        if (t == 35) {
            check_page(game, renderer, pass, 0);
            check_page(game, renderer, pass, bt::kWideExtra);
        }
        if (t == 43 || t == 55) {
            bt::Image lit, still;
            pass.render_screen(game, lit);
            pass.flashes = false;
            pass.render_screen(game, still);
            pass.flashes = true;
            if (t == 43) {
                check(lit.pixels != still.pixels, "shot did not illuminate its surroundings");
                check(std::equal(lit.pixels.begin(), lit.pixels.begin() + 120 * lit.width, still.pixels.begin()),
                      "light from the muzzle reached the far side of the room");
            } else {
                check(lit.pixels == still.pixels, "lighting persisted after the flash and sparks ended");
            }
        }
    }
    check_flash_option(game, renderer, pass);
    return failures ? 1 : 0;
}
