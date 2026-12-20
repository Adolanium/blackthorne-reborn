#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "render/renderer.h"

struct SDL_Renderer;

namespace bt {

class Audio;

// Scripted runs never read or overwrite the player's settings or saves.
// A route uses absolute input ticks even when resumed in another process.
class Playback {
public:
    std::filesystem::path shot, route;
    int ticks = 0;
    bool resume = false, record = false, pace = false;
    bool active() const { return !shot.empty() || !route.empty(); }
    int first_tick() const { return resume ? kCheckpoint : 0; }

    void prepare(Game& game, const std::string& input, const std::string& keys);
    void input(Game& game, int tick) const;
    void checkpoint(const Game& game, int tick) const;
    void mix(Audio& audio, int retraces);
    void begin_frame();
    void wait_for_present();
    void presented(const Game& game, int tick, int pass);
    void capture(SDL_Renderer* sdl, Image& frame, int tick) const;
    void finish();

private:
    static constexpr int kCheckpoint = 220;
    struct Span { int from, to; unsigned bits; };
    std::vector<Span> spans_;
    int keys_from_ = -1;
    std::string keys_;
    std::ofstream timing_, wave_;
    std::uint64_t start_ = 0, previous_ = 0, epoch_ = 0, frames_ = 0;
};

}  // namespace bt
