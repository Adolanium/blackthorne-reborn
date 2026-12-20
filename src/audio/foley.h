#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace bt {

class Game;
class DataSegment;

// Optional layers on the simulation's cues. All mutable state is owned by
// the audio mixer. Never advance an actor or consume the simulation RNG.
class Foley {
public:
    Foley();
    int load(const std::filesystem::path& directory);
    void play(int id, const DataSegment& ds);
    void update(const Game& game, bool travelling);
    void reset();
    void mix(float* out, int frames, float effects, float ambience);

private:
    enum Cue { Stone, Timber, Sand, Latch, Gear, Iron, Shot, Blast, Strike, Stop, Count };
    enum class Area { Quiet, Mine, Forest, Waste, Keep };
    static Area area(const DataSegment& ds);
    using Clip = std::vector<float>;
    struct Voice {
        const Clip* clip = nullptr;
        float cursor = 0, rate = 1, gain = 0;
    };
    void trigger(Cue cue, float gain, int delay = 0);
    std::array<Clip, Count> sounds_;
    std::array<Clip, 5> layers_;
    std::array<unsigned, Count> variants_{};
    std::array<Voice, 16> voices_{};
    unsigned voice_ = 0;

    // Track closed doors by actor slot and position. A door must lose
    // collision in the same room before it can start a collapse.
    struct Door { int x = -1, y = -1; };
    std::array<Door, 20> doors_{};
    int level_ = -1, x_ = -1, y_ = -1;
    Door collapse_;
    bool breaking_ = false, rolling_ = false;
    Area room_ = Area::Quiet;

    struct Wind {
        float low = 0, mid = 0, high = 0;
        float air = 0, rain = 0, rumble = 0;
    } wind_;
    std::uint32_t seed_ = 0x17CE;
    float phase_ = 0, motion_ = 0, travel_gain_ = 0, debris_gain_ = 0, drift_ = 0;
};

}  // namespace bt
