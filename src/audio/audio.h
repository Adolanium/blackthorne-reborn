#pragma once

#include <mutex>
#include <vector>

#include "data/archive.h"
#include "engine/data_segment.h"
#include "engine/vm.h"
#include "audio/foley.h"
#include "audio/music.h"

struct SDL_AudioStream;

namespace bt {

// A decoded digitized sample (Creative VOC), mono float.
struct Sample {
    int rate = 11111;
    std::vector<float> data;
};

// Decodes a Creative Voice File (block types 1 and 9, 8-bit unsigned PCM).
Sample decode_voc(const Bytes& voc);

// One clock and output bus for digitized samples, SoundFont and optional foley.
class Audio {
public:
    explicit Audio(const Archive& archive);
    ~Audio();
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;

    bool open();  // opens the default playback device; false if unavailable
    void close();  // before SDL_Quit, which would free the stream under us

    // Load layers and attach a sequencer before open(). The sequencer must
    // outlive this stream. Offline capture calls render() instead of open().
    int load_pack(const std::filesystem::path& directory);
    bool attach(Music& sequencer, const std::filesystem::path& soundfont, bool offline);
    void configure(bool enabled, float effects = 0.8f, float song = 0.8f, float ambience = 0.5f);
    Music* music = nullptr;

    // Acts on VM sound events, resolving ids through the game's tables
    // (sub_11D2E: ds:2964h maps a sound id to a sample or a MIDI effect).
    void handle(const VmEvent& event, const DataSegment& ds);
    void update(const Game& game);  // once per simulation tick after events
    void reset();  // discard effects belonging to a discarded timeline
    void render(float* stereo, int frames);  // interleaved stereo at Music::kRate

private:
    static void callback(void* user, SDL_AudioStream* stream, int additional, int total);

    struct Voice {
        int sample;
        double pos;
        Foley::Source source;
    };
    static constexpr int kMaxSamples = 24;
    std::vector<Sample> samples_;
    std::vector<Voice> voices_;
    Foley foley_;
    bool enhanced_ = false;
    float effects_ = 0.8f, song_ = 0.8f, ambience_ = 0.5f;
    int travel_sequence_ = -1;
    std::mutex mutex_;
    SDL_AudioStream* stream_ = nullptr;
};

}  // namespace bt
