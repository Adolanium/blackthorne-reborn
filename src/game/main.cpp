// Blackthorne Reborn: runs the original game logic on the reimplemented engine.
// Usage: blackthorne [path/to/DATA.DAT]   (BTHORNE.EXE must sit next to it)

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "audio/audio.h"
#include "data/archive.h"
#include "engine/game.h"
#include "game/controls.h"
#include "game/playback.h"
#include "render/enhanced.h"
#include "render/filters.h"
#include "render/renderer.h"
#include "render/relief_renderer.h"

namespace {

constexpr const char* kDefaultData = "C:/Program Files (x86)/Blizzard Classics/Blackthorne/BTHORNE/DATA.DAT";
// A frame is shown for as many 60 Hz retraces as the original waits for it
// (ds:5312h): 2 normally (30 frames a second), 1 after the FASTER cheat,
// 4 during fades.
double frame_seconds(const bt::Game& game) {
    const int retraces = game.frame_retraces();
    return (retraces >= 1 && retraces <= 8 ? retraces : 2) / 60.0;
}

// How the 320x240 frame reaches the window (F8 cycles).
enum class Filter { Sharp, Pixel, Smooth, Crt, Count };
constexpr const char* kFilterNames[] = {"sharp", "pixel perfect", "smooth (Scale4x)", "CRT"};

// Draws the frame into the window. Sharp and CRT upscale by the largest whole
// factor with nearest-neighbour and cover the rest with linear filtering, so
// the picture fills the window without uneven pixels or blur; Pixel uses only
// whole factors; Smooth runs Scale2x twice first.
class Display {
public:
    explicit Display(SDL_Renderer* sdl) : sdl_(sdl) {}
    ~Display() {
        for (SDL_Texture* t : {source_, prescaled_}) if (t) SDL_DestroyTexture(t);
    }
    Filter filter = Filter::Sharp;

    void present(const bt::Image& frame, bool flip, bool upload, SDL_Texture* rendered) {
        const bt::Image* image = &frame;
        if (!rendered && filter == Filter::Smooth && frame.height < 4 * bt::Renderer::kScreenHeight) {
            if (upload) {
                bt::scale2x(frame, x2_);
                if (frame.height == bt::Renderer::kScreenHeight) bt::scale2x(x2_, x4_);
            }
            image = frame.height == bt::Renderer::kScreenHeight ? &x4_ : &x2_;
        }
        if (!rendered) {
            source_ = fit(source_, image->width, image->height, SDL_TEXTUREACCESS_STREAMING);
            if (upload) SDL_UpdateTexture(source_, nullptr, image->pixels.data(), image->width * 4);
        }
        SDL_Texture* input = rendered ? rendered : source_;

        int ww = 0, wh = 0;
        SDL_GetCurrentRenderOutputSize(sdl_, &ww, &wh);
        const int whole = std::max(1, std::min(ww / frame.width, wh / frame.height));
        SDL_FRect dst;
        if (filter == Filter::Pixel && ww >= frame.width && wh >= frame.height) {
            dst = {static_cast<float>((ww - frame.width * whole) / 2), static_cast<float>((wh - frame.height * whole) / 2),
                   static_cast<float>(frame.width * whole), static_cast<float>(frame.height * whole)};
        } else {
            const float s = std::min(static_cast<float>(ww) / frame.width, static_cast<float>(wh) / frame.height);
            dst = {std::floor((ww - frame.width * s) / 2), std::floor((wh - frame.height * s) / 2), std::floor(frame.width * s),
                   std::floor(frame.height * s)};
        }
        SDL_Texture* shown = input;
        if (filter == Filter::Smooth) {
            SDL_SetTextureScaleMode(input, SDL_SCALEMODE_LINEAR);
        } else if (filter == Filter::Pixel || (frame.width * whole == dst.w && frame.height * whole == dst.h)) {
            SDL_SetTextureScaleMode(input, SDL_SCALEMODE_NEAREST);
        } else {
            SDL_SetTextureScaleMode(input, SDL_SCALEMODE_NEAREST);
            if (!prescaled_ || prescaled_->w != frame.width * whole || prescaled_->h != frame.height * whole) upload = true;
            prescaled_ = fit(prescaled_, frame.width * whole, frame.height * whole, SDL_TEXTUREACCESS_TARGET);
            SDL_SetTextureScaleMode(prescaled_, SDL_SCALEMODE_LINEAR);
            if (upload) {
                SDL_SetRenderTarget(sdl_, prescaled_);
                SDL_RenderTexture(sdl_, input, nullptr, nullptr);
                SDL_SetRenderTarget(sdl_, nullptr);
            }
            shown = prescaled_;
        }
        SDL_SetRenderDrawColor(sdl_, 0, 0, 0, 255);
        SDL_RenderClear(sdl_);
        SDL_RenderTexture(sdl_, shown, nullptr, &dst);
        if (filter == Filter::Crt) scanlines(dst, bt::Renderer::kScreenHeight);
        if (flip) SDL_RenderPresent(sdl_);
    }

private:
    SDL_Texture* fit(SDL_Texture* t, int w, int h, SDL_TextureAccess access) {
        if (t && t->w == w && t->h == h) return t;
        if (t) SDL_DestroyTexture(t);
        return SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ARGB8888, access, w, h);
    }
    // Darken the lower part of every source row, like the gaps between the
    // beam lines of a CRT; skipped when rows are too small to show them.
    void scanlines(const SDL_FRect& dst, int rows) {
        const float row = dst.h / static_cast<float>(rows);
        if (row < 2.5f) return;
        rects_.clear();
        for (int y = 0; y < rows; ++y)
            rects_.push_back({dst.x, dst.y + y * row + row * 0.6f, dst.w, row * 0.4f});
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdl_, 0, 0, 0, 110);
        SDL_RenderFillRects(sdl_, rects_.data(), static_cast<int>(rects_.size()));
    }

    SDL_Renderer* sdl_;
    SDL_Texture* source_ = nullptr;
    SDL_Texture* prescaled_ = nullptr;
    bt::Image x2_, x4_;
    std::vector<SDL_FRect> rects_;
};

void fail(const std::string& message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Blackthorne Reborn", message.c_str(), nullptr);
}

// settings.ini in the user's preference folder: one "key=value" per line.
struct Settings {
    Filter filter = Filter::Sharp;
    bool wide = false;
    bool enhanced = true;
    bool vista = false;
    bool relief = false;
    bool flashes = true;
    bool shake = true;
    bool foley = true;
    int effects = 80, music = 80, ambience = 50;
    std::string soundfont;  // empty: the first .sf2 in the settings folder or next to the game
    std::vector<bt::Binding> bindings = bt::default_bindings();
};

// The SoundFont for the music: the configured one, else the first .sf2 found
// in the settings folder or the game's folder.
std::filesystem::path find_soundfont(const Settings& s, const std::filesystem::path& settings_dir) {
    if (!s.soundfont.empty()) return std::filesystem::path(s.soundfont);
    const char* base = SDL_GetBasePath();
    for (const std::filesystem::path& dir : {settings_dir, std::filesystem::path(base ? base : "")}) {
        std::error_code ec;
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            std::string ext = entry.path().extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".sf2") return entry.path();
        }
    }
    return {};
}

Settings load_settings(const std::filesystem::path& path) {
    Settings s;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        if (line.rfind("filter=", 0) == 0) {
            const int f = std::atoi(line.c_str() + 7);
            if (f >= 0 && f < static_cast<int>(Filter::Count)) s.filter = static_cast<Filter>(f);
        } else if (line.rfind("soundfont=", 0) == 0) {
            s.soundfont = line.substr(10);
        } else if (line.rfind("enhanced=", 0) == 0) {
            s.enhanced = std::atoi(line.c_str() + 9) != 0;
        } else if (line.rfind("vista=", 0) == 0) {
            s.vista = std::atoi(line.c_str() + 6) != 0;
        } else if (line.rfind("relief=", 0) == 0) {
            s.relief = std::atoi(line.c_str() + 7) != 0;
        } else if (line.rfind("flashes=", 0) == 0) {
            s.flashes = std::atoi(line.c_str() + 8) != 0;
        } else if (line.rfind("shake=", 0) == 0) {
            s.shake = std::atoi(line.c_str() + 6) != 0;
        } else if (line.rfind("foley=", 0) == 0) {
            s.foley = std::atoi(line.c_str() + 6) != 0;
        } else if (line.rfind("effects=", 0) == 0) {
            s.effects = std::clamp(std::atoi(line.c_str() + 8), 0, 100);
        } else if (line.rfind("music=", 0) == 0) {
            s.music = std::clamp(std::atoi(line.c_str() + 6), 0, 100);
        } else if (line.rfind("ambience=", 0) == 0) {
            s.ambience = std::clamp(std::atoi(line.c_str() + 9), 0, 100);
        } else if (line.rfind("widescreen=", 0) == 0) {
            s.wide = std::atoi(line.c_str() + 11) != 0;
        } else if (line.rfind("key.", 0) == 0 && line.find('=') != std::string::npos) {
            const std::string name = line.substr(4, line.find('=') - 4);
            for (bt::Binding& b : s.bindings) {
                if (name != b.name) continue;
                std::vector<SDL_Scancode> keys;
                std::string list = line.substr(line.find('=') + 1);
                for (std::size_t pos = 0; pos <= list.size();) {
                    const std::size_t comma = std::min(list.find(',', pos), list.size());
                    const SDL_Scancode sc = SDL_GetScancodeFromName(list.substr(pos, comma - pos).c_str());
                    if (sc != SDL_SCANCODE_UNKNOWN) keys.push_back(sc);
                    pos = comma + 1;
                }
                if (!keys.empty()) b.keys = keys;
            }
        }
    }
    return s;
}

void save_settings(const std::filesystem::path& path, const Settings& s) {
    std::ofstream out(path);
    out << "filter=" << static_cast<int>(s.filter) << "\nwidescreen=" << (s.wide ? 1 : 0) << "\nsoundfont=" << s.soundfont
        << "\nenhanced=" << s.enhanced << "\nvista=" << s.vista << "\nrelief=" << s.relief << "\nflashes=" << s.flashes << "\nshake=" << s.shake
        << "\nfoley=" << s.foley << "\neffects=" << s.effects << "\nmusic=" << s.music << "\nambience=" << s.ambience
        << '\n';
    for (const bt::Binding& b : s.bindings) {
        out << "key." << b.name << '=';
        for (std::size_t i = 0; i < b.keys.size(); ++i) out << (i ? "," : "") << SDL_GetScancodeName(b.keys[i]);
        out << '\n';
    }
}

}  // namespace

// --shot runs a scripted sequence. --route runs the C1 playback check.
int main(int argc, char** argv) {
    std::filesystem::path data_path = kDefaultData;
    int wide_arg = -1, filter_arg = -1, level_arg = 0, width = bt::Renderer::kScreenWidth * 4, height = bt::Renderer::kScreenHeight * 4;
    int enhanced_arg = -1, vista_arg = -1, relief_arg = -1, flashes_arg = -1, shake_arg = -1;
    int foley_arg = -1, music_arg = -1, effects_arg = -1, ambience_arg = -1;
    std::filesystem::path packs;
    bt::Playback playback;
    std::string input_spec, keys_spec;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char* next = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--filter") filter_arg = std::atoi(next), ++i;
        else if (a == "--enhanced") enhanced_arg = std::atoi(next), ++i;
        else if (a == "--relief") relief_arg = std::atoi(next), ++i;
        else if (a == "--vista") vista_arg = std::atoi(next), ++i;
        else if (a == "--flashes") flashes_arg = std::atoi(next), ++i;
        else if (a == "--shake") shake_arg = std::atoi(next), ++i;
        else if (a == "--foley") foley_arg = std::atoi(next), ++i;
        else if (a == "--music") music_arg = std::atoi(next), ++i;
        else if (a == "--effects") effects_arg = std::atoi(next), ++i;
        else if (a == "--ambience") ambience_arg = std::atoi(next), ++i;
        else if (a == "--packs") packs = next, ++i;
        else if (a == "--wide") wide_arg = std::atoi(next), ++i;
        else if (a == "--level") level_arg = static_cast<int>(std::strtol(next, nullptr, 16)), ++i;
        else if (a == "--ticks") playback.ticks = std::atoi(next), ++i;
        else if (a == "--shot") playback.shot = next, ++i;
        else if (a == "--route") playback.route = next, ++i;
        else if (a == "--resume") playback.resume = true;
        else if (a == "--record") playback.record = true;
        else if (a == "--pace") playback.pace = true;
        else if (a == "--input") input_spec = next, ++i;
        else if (a == "--keys") keys_spec = next, ++i;
        else if (a == "--size") {
            char* end = nullptr;
            width = static_cast<int>(std::strtol(next, &end, 10));
            height = *end == 'x' ? std::atoi(end + 1) : height;
            ++i;
        }
        else data_path = a;
    }
    if (playback.route.empty() && (playback.resume || playback.record || playback.pace)) return 2;
    std::unique_ptr<bt::Archive> archive;
    std::unique_ptr<bt::Game> game;
    try {
        archive = std::make_unique<bt::Archive>(data_path);
        game = std::make_unique<bt::Game>(*archive, data_path.parent_path() / "BTHORNE.EXE");
        game->boot();
        if (level_arg) game->start_level(level_arg);
        if (playback.active()) playback.prepare(*game, input_spec, keys_spec);
    } catch (const std::exception& ex) {
        if (playback.active()) { std::fprintf(stderr, "%s\n", ex.what()); return 2; }
        fail(std::string(ex.what()) + "\n\nUsage: blackthorne <path to BTHORNE/DATA.DAT>");
        return 1;
    }
    const bt::Renderer renderer(*archive);
    bt::Music music(*archive);
    bt::Audio audio(*archive);

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return 1;
    SDL_Gamepad* pad = nullptr;
    char* pref = playback.active() ? nullptr : SDL_GetPrefPath("Adolanium", "BlackthorneReborn");
    const std::filesystem::path save_path = std::filesystem::path(pref ? pref : "") / "quicksave.bts";
    const std::filesystem::path settings_path = std::filesystem::path(pref ? pref : "") / "settings.ini";
    // The game's own progress file (the original's d:\savegame.000): the 4
    // characters of the last level password, read by CONTINUE (opcode FB).
    const std::filesystem::path password_path = std::filesystem::path(pref ? pref : "") / "savegame.000";
    if (!playback.active()) game->vm().load_password_ = [password_path](std::array<char, 4>& pw) {
        std::ifstream in(password_path, std::ios::binary);
        return static_cast<bool>(in.read(pw.data(), 4));
    };
    SDL_free(pref);
    SDL_Window* window = nullptr;
    SDL_Renderer* sdl = nullptr;
    // A single-threaded D3D11 device cannot record isolated command lists.
#ifdef _WIN32
    SDL_SetHint(SDL_HINT_RENDER_DIRECT3D_THREADSAFE, "1");
#endif
    if (!SDL_CreateWindowAndRenderer("Blackthorne Reborn", width, height,
                                     playback.active() ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE, &window, &sdl))
        return 1;
    const bool vsync = SDL_SetRenderVSync(sdl, playback.active() ? 0 : 1);
    Settings settings = playback.active() ? Settings{} : load_settings(settings_path);
    // Keep scripted comparisons on the reference path unless requested.
    if (playback.active()) settings.enhanced = false;
    if (vista_arg >= 0) {
        settings.vista = vista_arg != 0;
        settings.relief = false;
    }
    if (relief_arg >= 0) settings.relief = relief_arg != 0;
    if (relief_arg > 0) settings.enhanced = true;
    if (settings.relief) settings.vista = true;
    if (vista_arg > 0) settings.enhanced = true;
    if (enhanced_arg >= 0) settings.enhanced = enhanced_arg != 0;
    if (flashes_arg >= 0) settings.flashes = flashes_arg != 0;
    if (shake_arg >= 0) settings.shake = shake_arg != 0;
    if (packs.empty()) {
        const char* base = SDL_GetBasePath();
        packs = std::filesystem::path(base ? base : "") / "packs";
    }
    bt::EnhancedRenderer enhanced(renderer);
    enhanced.flashes = settings.flashes;
    enhanced.vista = settings.vista;
    const unsigned vistas = settings.vista ? enhanced.load_vistas(packs / "vista") : 0;
    const auto material_count = enhanced.materials.load(packs / "strata");
    bt::ReliefRenderer relief(renderer);
    auto start_relief = [&] {
        if (!relief.available() && !relief.open(sdl, packs, enhanced.materials)) {
            settings.relief = false;
            SDL_Log("This display uses the Vista fallback");
        }
    };
    if (settings.relief) start_relief();
    if (playback.active()) settings.foley = false;
    if (foley_arg >= 0) settings.foley = foley_arg != 0;
    if (music_arg >= 0) settings.music = std::min(100, music_arg);
    if (effects_arg >= 0) settings.effects = std::min(100, effects_arg);
    if (ambience_arg >= 0) settings.ambience = std::min(100, ambience_arg);
    auto configure_audio = [&] {
        audio.configure(settings.foley, settings.effects / 100.f, settings.music / 100.f, settings.ambience / 100.f);
    };
    const int layer_count = audio.load_pack(packs / "foley");
    configure_audio();
    audio.attach(music, find_soundfont(settings, settings_path.parent_path()), playback.active());
    if (!playback.active()) audio.open();
    if (!playback.route.empty() && !playback.resume) {
        std::ofstream report(playback.route / "session.txt");
        report << "SDL " << SDL_GetRendererName(sdl) << ", " << (settings.enhanced ? (settings.relief ? "relief" : settings.vista ? "vista" : "enhanced") : "classic")
               << ", relief maps " << relief.assets() << "/2, vistas " << vistas << "/4"
               << ", materials " << material_count << "/4, foley " << (settings.foley ? "on" : "off")
               << ", layers " << layer_count << "/5, SoundFont " << (music.using_soundfont() ? "loaded" : "unavailable")
               << ", music " << settings.music << "%\n";
    }
    auto restore_audio = [&] {
        audio.reset();
        const auto& ds = game->machine().ds;
        music.stop();
        if (audio.music && ds.u16(0x386) < 8) {
            music.load(ds.u16(0x386));
            if (ds.u16(0x37E) && ds.u16(0x38E)) music.start();
        }
    };
    if (playback.resume) restore_audio();
    auto display = std::make_unique<Display>(sdl);
    if (filter_arg >= 0 && filter_arg < static_cast<int>(Filter::Count)) settings.filter = static_cast<Filter>(filter_arg);
    if (wide_arg >= 0) settings.wide = wide_arg != 0;
    display->filter = settings.filter;
    bt::RenderOptions render_opt;
    render_opt.extra = settings.wide ? bt::kWideExtra : 0;
    render_opt.shake = settings.shake;
    SDL_Texture* rendered = nullptr;
    auto draw = [&](bt::Image& frame) {
        rendered = nullptr;
        if (settings.enhanced && settings.relief) {
            rendered = relief.render(*game, render_opt, settings.flashes, playback.record ? &frame : nullptr);
            if (rendered) {
                frame.width = rendered->w;
                frame.height = rendered->h;
                return;
            }
            if (!relief.available()) settings.relief = false;
        }
        if (settings.enhanced) enhanced.render_screen(*game, frame, render_opt);
        else renderer.render_screen(*game, frame, render_opt);
    };
    // What the game asks of the host after a tick: sounds and music, saving
    // the level password, quitting. Returns false when the game quits.
    auto handle_events = [&]() {
        bool keep_running = true;
        for (const bt::VmEvent& ev : game->vm().events()) {
            if (ev.kind == bt::VmEvent::Kind::Quit) keep_running = false;
            if (!playback.active() && ev.kind == bt::VmEvent::Kind::SavePassword) {  // sub_10C0D writes ds:64E7h
                const bt::DataSegment& ds = game->machine().ds;
                const char pw[4] = {static_cast<char>(ds.u8(0x64E7)), static_cast<char>(ds.u8(0x64E8)),
                                    static_cast<char>(ds.u8(0x64E9)), static_cast<char>(ds.u8(0x64EA))};
                std::ofstream(password_path, std::ios::binary).write(pw, 4);
            }
            audio.handle(ev, game->machine().ds);
        }
        audio.update(*game);
        if (settings.enhanced) enhanced.tick(*game);
        game->vm().events().clear();
        return keep_running;
    };
    if (playback.active()) {
        bt::Image frame;
        const bool profile = !playback.route.empty();
        unsigned mesh_frames = 0, builds = 0, fitted = 0;
        std::size_t room_peak = 0, actor_peak = 0;
        bool ok = true;
        try {
            for (int tick = playback.first_tick(); tick < playback.ticks; ++tick) {
                if (profile) playback.begin_frame();
                playback.input(*game, tick);
                game->tick();
                const bool running = handle_events();
                playback.mix(audio, std::clamp(game->frame_retraces(), 1, 8));
                playback.checkpoint(*game, tick);
                draw(frame);
                if (profile && rendered) {
                    const auto& scene = relief.frame();
                    ++mesh_frames;
                    fitted += scene.fitted ? 1 : 0;
                    builds += scene.changed ? 1 : 0;
                    room_peak = std::max(room_peak, scene.room.vertices.size() / 3);
                    actor_peak = std::max(actor_peak, scene.actors.vertices.size() / 3);
                }
                const int passes = profile ? std::clamp(game->frame_retraces(), 1, 8) : 1;
                for (int pass = 0; pass < passes; ++pass) {
                    if (pass) playback.begin_frame();
                    display->present(frame, false, pass == 0, rendered);
                    if (!pass && (profile || !running || tick + 1 == playback.ticks))
                        playback.capture(sdl, frame, tick);
                    if (profile) {
                        playback.wait_for_present();
                        if (!SDL_RenderPresent(sdl)) throw std::runtime_error(SDL_GetError());
                        playback.presented(*game, tick, pass);
                    }
                }
                if (!running) break;
            }
            playback.finish();
            if (profile && relief_arg > 0) {
                std::ofstream report(playback.route / "session.txt", std::ios::app);
                report << (playback.resume ? "Resume" : "Route") << " 3D ticks " << mesh_frames
                       << ", room builds " << builds << ", peak triangles " << room_peak << " room, "
                       << actor_peak << " actors, player models " << relief.pose_count()
                       << ", fitted ticks " << fitted << "\n";
                if (!relief.available() || !mesh_frames || !room_peak || !actor_peak)
                    throw std::runtime_error("3D route did not render both mesh layers");
            }
        } catch (const std::exception& ex) {
            std::fprintf(stderr, "playback error: %s\n", ex.what());
            ok = false;
        }
        relief.close();
        display.reset();
        SDL_DestroyRenderer(sdl);
        SDL_DestroyWindow(window);
        audio.close();
        music.close();
        SDL_Quit();
        return ok ? 0 : 1;
    }
    // Write the file on first run so the bindings are easy to find and edit.
    if (!std::filesystem::exists(settings_path)) save_settings(settings_path, settings);

    bt::Image frame;
    double acc = 0;
    Uint64 last = SDL_GetTicksNS();
    bool dirty = true;
    for (bool running = true; running;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || e.type == SDL_EVENT_RENDER_TARGETS_RESET ||
                e.type == SDL_EVENT_RENDER_DEVICE_RESET) dirty = true;
            if (e.type == SDL_EVENT_RENDER_DEVICE_RESET && relief.available()) {
                relief.close();
                if (settings.relief) start_relief();
            }
            if (e.type == SDL_EVENT_QUIT) running = false;
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_F11)
                SDL_SetWindowFullscreen(window, !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F10) {
                settings.foley = !settings.foley;
                configure_audio();
                save_settings(settings_path, settings);
                SDL_SetWindowTitle(window, settings.foley ? "Blackthorne Reborn - enhanced sound" : "Blackthorne Reborn - classic sound");
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F3) {
                settings.relief = !settings.enhanced || !settings.relief;
                settings.enhanced = settings.vista = enhanced.vista = true;
                if (settings.relief) start_relief();
                else relief.close();
                enhanced.load_vistas(packs / "vista");
                dirty = true;
                save_settings(settings_path, settings);
                SDL_SetWindowTitle(window, settings.relief ? "Blackthorne Reborn - 3D" : "Blackthorne Reborn - Vista");
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F4) {
                settings.vista = settings.relief || !settings.enhanced || !settings.vista;
                settings.relief = false;
                relief.close();
                settings.enhanced = true;
                enhanced.vista = settings.vista;
                if (settings.vista) enhanced.load_vistas(packs / "vista");
                dirty = true;
                save_settings(settings_path, settings);
                SDL_SetWindowTitle(window, settings.vista ? "Blackthorne Reborn - Vista" : "Blackthorne Reborn - enhanced");
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F6) {
                settings.enhanced = !settings.enhanced;
                enhanced.reset();
                dirty = true;
                save_settings(settings_path, settings);
                SDL_SetWindowTitle(window, !settings.enhanced ? "Blackthorne Reborn - classic" :
                                   settings.relief ? "Blackthorne Reborn - 3D" :
                                   settings.vista ? "Blackthorne Reborn - Vista" : "Blackthorne Reborn - enhanced");
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F8) {
                display->filter = static_cast<Filter>((static_cast<int>(display->filter) + 1) % static_cast<int>(Filter::Count));
                dirty = true;
                settings.filter = display->filter;
                save_settings(settings_path, settings);
                SDL_SetWindowTitle(window, (std::string("Blackthorne Reborn - ") + kFilterNames[static_cast<int>(display->filter)]).c_str());
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {  // letters and digits for passwords and cheats
                const SDL_Keycode k = e.key.key;
                if (k >= SDLK_A && k <= SDLK_Z) game->type_key(static_cast<char>('A' + (k - SDLK_A)));
                else if (k >= SDLK_0 && k <= SDLK_9) game->type_key(static_cast<char>('0' + (k - SDLK_0)));
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F7) {
                dirty = true;
                settings.wide = !settings.wide;
                render_opt.extra = settings.wide ? bt::kWideExtra : 0;
                save_settings(settings_path, settings);
                SDL_SetWindowTitle(window, settings.wide ? "Blackthorne Reborn - widescreen" : "Blackthorne Reborn - 4:3");
            }
            if (e.type == SDL_EVENT_GAMEPAD_ADDED && !pad) pad = SDL_OpenGamepad(e.gdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED && pad && SDL_GetGamepadID(pad) == e.gdevice.which) {
                SDL_CloseGamepad(pad);
                pad = nullptr;
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && (e.key.key == SDLK_F5 || e.key.key == SDLK_F9)) {
                try {
                    if (e.key.key == SDLK_F5) game->save_state(save_path);
                    else {
                        game->load_state(save_path);
                        restore_audio();
                        enhanced.reset();
                        dirty = true;
                    }
                    SDL_SetWindowTitle(window, e.key.key == SDLK_F5 ? "Blackthorne Reborn - saved" : "Blackthorne Reborn - loaded");
                } catch (const std::exception& ex) {
                    SDL_SetWindowTitle(window, (std::string("Blackthorne Reborn - ") + ex.what()).c_str());
                }
            }
        }
        const Uint64 now = SDL_GetTicksNS();
        acc += static_cast<double>(now - last) / 1e9;
        last = now;
        for (int steps = 0; acc >= frame_seconds(*game) && steps < 5; ++steps) {
            acc -= frame_seconds(*game);
            game->set_input(static_cast<std::uint16_t>(bt::read_controls(settings.bindings, SDL_GetKeyboardState(nullptr)) | bt::read_gamepad(pad)));
            try {
                game->tick();
            } catch (const std::exception& ex) {
                fail(std::string("The engine stopped: ") + ex.what());
                running = false;
                break;
            }
            dirty = true;
            if (!handle_events()) running = false;
        }
        if (acc > frame_seconds(*game) * 5) acc = 0;  // don't spiral after a stall

        if (dirty) draw(frame);
        display->present(frame, true, dirty, rendered);
        dirty = false;
        if (!vsync) {
            const Uint64 elapsed = SDL_GetTicksNS() - now;
            constexpr Uint64 period = 1000000000 / 60;
            if (elapsed < period) SDL_DelayPrecise(period - elapsed);
        }
    }
    if (pad) SDL_CloseGamepad(pad);
    relief.close();
    display.reset();
    SDL_DestroyRenderer(sdl);
    SDL_DestroyWindow(window);
    audio.close();
    music.close();
    SDL_Quit();
    return 0;
}
