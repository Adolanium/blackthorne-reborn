#include "game/playback.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

#include "audio/audio.h"

namespace bt {

void Playback::prepare(Game& game, const std::string& input, const std::string& keys) {
    std::string spec = input;
    if (!route.empty()) {
        if (!shot.empty() || !input.empty() || !keys.empty() || (record && pace))
            throw std::runtime_error("use --route separately from --shot/--input/--keys and choose --record or --pace");
        if (!ticks) ticks = 480;
        std::filesystem::create_directories(route);
        game.vm().events().clear();
        if (resume) game.load_state(route / "checkpoint.bts");
        else game.load_level(0xC1, 856, 396);
        spec = "40-43:800,190-193:40,225-276:220,280-340:4,345-385:220,405-409:40,450-453:40";
        if (record) {
            wave_.exceptions(std::ios::badbit | std::ios::failbit);
            wave_.open(route / (resume ? "resume.wav" : "mix.wav"), std::ios::binary);
            wave_ << std::string(44, '\0');  // header filled in after the last tick
        }
        timing_.exceptions(std::ios::badbit | std::ios::failbit);
        timing_.open(route / (resume ? "resume.csv" : "frames.csv"));
        timing_ << "tick,pass,frame,work_us,interval_us,level,camera_x,camera_y,x,y,door,saveable\n";
    }
    if (ticks <= first_tick()) throw std::runtime_error("no ticks to play");
    for (std::size_t pos = 0; pos < spec.size();) {
        const auto end = std::min(spec.find(',', pos), spec.size());
        const auto part = spec.substr(pos, end - pos);
        char* p = nullptr;
        Span s{};
        s.from = s.to = static_cast<int>(std::strtol(part.c_str(), &p, 10));
        if (*p == '-') s.to = static_cast<int>(std::strtol(p + 1, &p, 10));
        if (*p == ':') {
            s.bits = static_cast<unsigned>(std::strtoul(p + 1, nullptr, 16));
            spans_.push_back(s);
        }
        pos = end + 1;
    }
    if (const auto colon = keys.find(':'); colon != std::string::npos) {
        keys_from_ = std::atoi(keys.c_str());
        keys_ = keys.substr(colon + 1);
    }
}

void Playback::input(Game& game, int tick) const {
    if (!route.empty() && tick == 40) {
        auto& ds = game.machine().ds;
        ds.set_u16(0x1CB0, 0);
        ds.set_u16(0x1CB2, 5);  // select a hover bomb as in the door regression
    }
    unsigned bits = 0;
    for (const Span& s : spans_)
        if (s.from <= tick && tick <= s.to) bits |= s.bits;
    game.set_input(static_cast<std::uint16_t>(bits));
    const int k = tick - keys_from_;
    if (keys_from_ >= 0 && k >= 0 && k < static_cast<int>(keys_.size()))
        game.type_key(keys_[static_cast<std::size_t>(k)]);
}

void Playback::checkpoint(const Game& game, int tick) const {
    if (!route.empty() && tick + 1 == kCheckpoint) game.save_state(route / "checkpoint.bts");
}

void Playback::mix(Audio& audio, int retraces) {
    constexpr int frames = Music::kRate / 60;
    std::array<float, frames * 2> samples;
    for (int i = 0; i < retraces; ++i) {
        audio.render(samples.data(), frames);
        if (!record) continue;
        std::array<std::uint16_t, frames * 2> pcm;
        for (std::size_t k = 0; k < samples.size(); ++k) {
            if (!std::isfinite(samples[k]) || std::abs(samples[k]) > 1)
                throw std::runtime_error("invalid sample in output mix");
            pcm[k] = SDL_Swap16LE(static_cast<std::uint16_t>(std::lround(samples[k] * 32767)));
        }
        wave_.write(reinterpret_cast<const char*>(pcm.data()), sizeof(pcm));
    }
}

void Playback::begin_frame() {
    start_ = SDL_GetTicksNS();
    if (!epoch_) epoch_ = start_;
}

// Wait after composing, so held frames and newly drawn frames have the same
// deadline. Do not charge deliberate waiting to the work counter.
void Playback::wait_for_present() {
    if (!pace) return;
    const auto due = epoch_ + (frames_ + 1) * 1000000000ull / 60;
    const auto time = SDL_GetTicksNS();
    if (due > time) {
        SDL_DelayPrecise(due - time);
        start_ += SDL_GetTicksNS() - time;
    }
}

void Playback::presented(const Game& game, int tick, int pass) {
    const auto now = SDL_GetTicksNS();
    const auto& m = game.machine();
    timing_ << tick << ',' << pass << ',' << frames_ << ',' << (now - start_) / 1000 << ','
            << (previous_ ? (now - previous_) / 1000 : 0) << ',' << game.level_id() << ','
            << game.camera_x() << ',' << game.camera_y() << ',' << m.ds.field(field::kX, 0) << ','
            << m.ds.field(field::kY, 0) << ',' << (m.cell(62, 19) >> 10) << ',' << game.can_save() << '\n';
    previous_ = now;
    ++frames_;
}

void Playback::capture(SDL_Renderer* sdl, Image& frame, int tick) const {
    if (!route.empty() && record) {
        // Store one source frame per game tick. The CSV gives its exact hold time.
        SDL_Surface* surface = SDL_CreateSurfaceFrom(frame.width, frame.height, SDL_PIXELFORMAT_ARGB8888,
                                                     frame.pixels.data(), frame.width * 4);
        const auto file = route / ("tick-" + std::to_string(tick) + ".bmp");
        const bool ok = surface && SDL_SaveBMP(surface, file.string().c_str());
        SDL_DestroySurface(surface);
        if (!ok) throw std::runtime_error(SDL_GetError());
    }
    if (route.empty() || (record && (tick == 80 || tick == 164 || tick == 193 || tick == 380 || tick == 428))
        || tick + 1 == ticks) {
        SDL_Surface* pixels = SDL_RenderReadPixels(sdl, nullptr);
        const auto name = (resume ? "resume-" : "screen-") + std::to_string(tick) + ".png";
        const bool ok = pixels && (route.empty() ? SDL_SaveBMP(pixels, shot.string().c_str())
                                               : SDL_SavePNG(pixels, (route / name).string().c_str()));
        SDL_DestroySurface(pixels);
        if (!ok) throw std::runtime_error(SDL_GetError());
    }
}

void Playback::finish() {
    if (timing_.is_open()) timing_.close();
    if (!wave_.is_open()) return;
    const auto bytes = static_cast<std::uint32_t>(wave_.tellp()) - 44;
    wave_.seekp(0);
    auto word = [&](std::uint32_t n) {
        const auto little = SDL_Swap32LE(n);
        wave_.write(reinterpret_cast<const char*>(&little), sizeof(little));
    };
    wave_ << "RIFF";
    word(bytes + 36);
    wave_ << "WAVEfmt ";
    word(16);
    word(1 | (2 << 16));  // PCM, stereo
    word(Music::kRate);
    word(Music::kRate * 4);
    word(4 | (16 << 16));  // block alignment, sample bits
    wave_ << "data";
    word(bytes);
    wave_.close();
}

}  // namespace bt
