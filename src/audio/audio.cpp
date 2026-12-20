#include "audio/audio.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "engine/game.h"

namespace bt {
namespace {

constexpr int kFirstSampleEntry = 37;  // resource 0x26, loaded in order by sub_11BFD
constexpr int kSampleCount = 27;
constexpr std::uint16_t kSoundOn = 0x380;
constexpr std::uint16_t kSoundTable = 0x2964;
constexpr std::uint16_t kNoSound = 0x3E8;

}  // namespace

Sample decode_voc(const Bytes& voc) {
    Sample s;
    if (voc.size() < 26 || std::memcmp(voc.data(), "Creative Voice File", 19) != 0) return s;
    std::size_t o = voc[20] | (voc[21] << 8);
    while (o + 4 <= voc.size()) {
        const int type = voc[o];
        if (type == 0) break;
        const std::size_t size = voc[o + 1] | (voc[o + 2] << 8) | (static_cast<std::size_t>(voc[o + 3]) << 16);
        const std::size_t body = o + 4;
        std::size_t data = 0, end = std::min(body + size, voc.size());
        if (type == 1 && size >= 2) {  // time constant, codec, 8-bit PCM
            s.rate = 1000000 / (256 - voc[body]);
            data = body + 2;
        } else if (type == 9 && size >= 12) {  // u32 rate, bits, channels, codec, reserved
            s.rate = static_cast<int>(voc[body] | (voc[body + 1] << 8) | (voc[body + 2] << 16) | (static_cast<std::uint32_t>(voc[body + 3]) << 24));
            data = body + 12;
        } else if (type == 2) {  // continuation of the previous block
            data = body;
        }
        for (std::size_t i = data; data && i < end; ++i) s.data.push_back((static_cast<int>(voc[i]) - 128) / 128.0f);
        o = body + size;
    }
    return s;
}

Audio::Audio(const Archive& archive) {
    voices_.reserve(kMaxSamples);
    for (int i = 0; i < kSampleCount; ++i) samples_.push_back(decode_voc(archive.entry(kFirstSampleEntry + i)));
}

Audio::~Audio() { close(); }

void Audio::close() {
    if (stream_) SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
}

bool Audio::open() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, Music::kRate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &Audio::callback, this);
    if (!stream_) return false;
    SDL_ResumeAudioStreamDevice(stream_);
    return true;
}

bool Audio::attach(Music& sequencer, const std::filesystem::path& soundfont, bool offline) {
    sequencer.set_gains(song_, enhanced_ ? effects_ * 0.46f : effects_);
    music = (offline ? sequencer.open_offline(soundfont) : sequencer.open(soundfont)) ? &sequencer : nullptr;
    return music != nullptr;
}

int Audio::load_pack(const std::filesystem::path& directory) {
    return foley_.load(directory);
}

void Audio::configure(bool enabled, float effects, float song, float ambience) {
    auto gain = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; };
    std::lock_guard<std::mutex> lock(mutex_);
    if (enhanced_ != enabled) {
        foley_.reset();
        if (music && travel_sequence_ >= 0) {
            if (enabled) music->stop_effect(travel_sequence_);
            else music->play_effect(travel_sequence_);
        }
    }
    enhanced_ = enabled;
    effects_ = gain(effects);
    song_ = gain(song);
    ambience_ = gain(ambience);
    if (music) music->set_gains(song_, enhanced_ ? effects_ * 0.46f : effects_);
}

void Audio::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (music) music->stop_effect();
    voices_.clear();
    foley_.reset();
    travel_sequence_ = -1;
}

void Audio::handle(const VmEvent& event, const DataSegment& ds) {
    using Kind = VmEvent::Kind;
    if (music) {
        switch (event.kind) {
            case Kind::MusicLoad: music->load(event.id); return;
            case Kind::MusicStart: music->start(); return;
            case Kind::MusicRestart: if (ds.u16(0x37E)) music->start(); return;
            case Kind::MusicStop: music->stop(); return;
            case Kind::MidiEffect: music->play_effect(event.id); return;
            default: break;
        }
    }
    if (event.kind == Kind::StopAllSounds) return reset();
    const bool play = event.kind == Kind::PlaySound;
    if (!play && event.kind != Kind::StopSound) return;
    if (play && !ds.u16(kSoundOn)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    // Foot contacts have real script timing even when their sound table
    // entry is silent. Dispatch them before interpreting the driver table.
    Foley::Source source;
    if (enhanced_) {
        if (play) source = foley_.play(event.id, ds);
        else foley_.stop(event.id);
    }
    const std::uint16_t v = ds.u16(static_cast<std::uint16_t>(kSoundTable + (event.id - 0x80) * 2));
    if (v == kNoSound || v == 0xFFFF) return;
    if (!(v & 0x8000)) {
        if (event.id == 0x81 && v == 8) {
            travel_sequence_ = play ? static_cast<int>(v) : -1;
            // Enhanced travel is a single continuous sound. Corner events
            // refresh its owner without restarting the MIDI sweep.
            if (enhanced_) return;
        }
        if (!music) return;
        if (play) music->play_effect(v);
        else music->stop_effect(v);
        return;
    }
    const int index = v & 0xFFF;
    if (!play) {
        std::erase_if(voices_, [index](const Voice& voice) { return voice.sample == index; });
    } else if (index < static_cast<int>(samples_.size()) && !samples_[index].data.empty()) {
        if (voices_.size() >= kMaxSamples) voices_.erase(voices_.begin());
        voices_.push_back({index, 0.0, source});
    }
}

void Audio::update(const Game& game) {
    const auto& ds = game.machine().ds;
    std::lock_guard<std::mutex> lock(mutex_);
    if (travel_sequence_ >= 0) {
        // Impact normally posts StopSound. A despawn or room unload may
        // remove the bomb first. Stop only the sequence that belonged to it.
        bool live = false;
        for (int s = 0; s < std::min<int>(ds.s16(ds_addr::kActorEnd), 0x28); s += 2)
            if (ds.field(field::kScriptSeg, s) && ds.field(field::kType, s) == 0x19) live = true;
        if (!live || !ds.u16(kSoundOn)) {
            if (music) music->stop_effect(travel_sequence_);
            travel_sequence_ = -1;
        }
    }
    if (enhanced_) foley_.update(game, travel_sequence_ >= 0);
}

void Audio::callback(void* user, SDL_AudioStream* stream, int additional, int) {
    auto* self = static_cast<Audio*>(user);
    constexpr int bytes_per_frame = 2 * sizeof(float);
    int left = additional / bytes_per_frame;
    std::array<float, 1024> buffer;
    while (left > 0) {
        const int n = std::min(left, static_cast<int>(buffer.size() / 2));
        self->render(buffer.data(), n);
        if (!SDL_PutAudioStreamData(stream, buffer.data(), n * bytes_per_frame)) break;
        left -= n;
    }
}

void Audio::render(float* out, int frames) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (music) music->render(out, frames);
    else std::fill_n(out, 2 * frames, 0.0f);

    for (Voice& v : voices_) {
        const Sample& s = samples_[v.sample];
        const double step = static_cast<double>(s.rate) / Music::kRate;
        const float pan = enhanced_ ? v.source.pan : 0;
        const float trim = enhanced_ ? 0.72f * v.source.trim : 1;
        for (int i = 0; i < frames; ++i) {
            const std::size_t k = static_cast<std::size_t>(v.pos);
            if (k + 1 >= s.data.size()) break;
            const float t = static_cast<float>(v.pos - static_cast<double>(k));
            const float value = (s.data[k] * (1 - t) + s.data[k + 1] * t) * effects_ * trim;
            out[2 * i] += value * (1 - pan);
            out[2 * i + 1] += value * (1 + pan);
            v.pos += step;
        }
    }
    std::erase_if(voices_, [&](const Voice& v) {
        return v.pos >= static_cast<double>(samples_[v.sample].data.size()) - 1;
    });
    if (enhanced_) foley_.mix(out, frames, effects_, ambience_);
    // Leave quiet passages linear. Compress peaks after combining all buses.
    for (int i = 0; i < frames * 2; ++i) {
        const float over = std::abs(out[i]) - 0.8f;
        if (over > 0) out[i] = std::copysign(0.8f + 0.18f * over / (0.18f + over), out[i]);
        // Reserve headroom for intersample peaks in wide-band transients.
        if (enhanced_) out[i] *= 0.88f;
    }
}

}  // namespace bt
