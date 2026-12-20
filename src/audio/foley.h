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
    // Apply the same position and trim to the matching digitized sound.
    struct Source { float pan = 0, trim = 1; };
    Source play(int id, const DataSegment& ds);
    void stop(int id);
    void update(const Game& game, bool travelling);
    void reset();
    void mix(float* out, int frames, float effects, float ambience);

private:
    enum Cue { Stone, Timber, Sand, Latch, Gear, Iron, Shot, Blast, Strike, Stop, Count };
    enum class Area { Quiet, Mine, Forest, Waste, Keep };
    static Area area(const DataSegment& ds);
    using Clip = std::vector<float>;
    struct Path {
        float cursor = 0, rate = 1, gain = 0, pan = 0;
        float damping = 1, filtered = 0;
    };
    struct Voice {
        const Clip* clip = nullptr;
        // The dry contact and both early reflections share a lifetime.
        std::array<Path, 3> paths{};
        int owner = 0;
    };
    void trigger(Cue cue, float gain, int delay = 0, float pan = 0);
    void acoustics(const Game& game);
    struct Return { int delay = 0; float gain = 0; };
    std::array<Return, 2> walls_{};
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
    float door_pan_ = 0;
    int fragments_ = 0;
    Area room_ = Area::Quiet;

    struct Wind {
        float low = 0, mid = 0, high = 0;
        float air = 0, rain = 0, rumble = 0;
        float exposure = 1, gust = 0, swell = 0;
    } wind_;
    struct Water {
        float wash = 0, spray = 0, spread = 0;
        float gain = 0, pan = 0, target = 0, direction = 0;
        float churn = 0, crest = 0;
    } water_;
    struct Travel {
        float pan = 0, gain = 0, brightness = 0, filtered = 0;
        float target_pan = 0, level = 0, cutoff = 0;
        float phase = 0, motion = 0;
    } travel_;
    std::uint32_t seed_ = 0x17CE;
    float debris_gain_ = 0;
};

}  // namespace bt
