#include "audio/foley.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <numbers>

#include "audio/music.h"
#include "engine/game.h"

namespace bt {
namespace {

constexpr float kRate = Music::kRate;
constexpr float kTau = 2.0f * std::numbers::pi_v<float>;

float noise(std::uint32_t& seed) {
    seed = 1664525u * seed + 1013904223u;
    return static_cast<float>(seed >> 8) / 8388608.0f - 1.0f;
}

// Each dry contact has a short noise attack and two decaying resonances.
// Low impacts pitch down, while a metal strike retains a longer high ring.
std::vector<float> contact(float seconds, float tone, float ring, float grit, float fall) {
    std::vector<float> clip(static_cast<std::size_t>(seconds * kRate));
    std::uint32_t seed = static_cast<std::uint32_t>(tone * 971);
    float body = 0, low = 0;
    for (std::size_t i = 0; i < clip.size(); ++i) {
        const float t = static_cast<float>(i) / kRate;
        const float env = std::exp(-6 * t / seconds);
        body += tone * (1 + fall * env) * kTau / kRate;
        const float n = noise(seed);
        low += 0.18f * (n - low);
        const float attack = std::min(t * 3100, 1.0f);
        const float metal = std::sin(ring * kTau * t) + 0.35f * std::sin(ring * 1.617f * kTau * t);
        clip[i] = attack * env * (0.50f * std::sin(body) + 0.14f * metal + grit * (low + env * n));
    }
    return clip;
}

std::vector<float> read_layer(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 512 * 1024 || ec) return {};
    SDL_AudioSpec spec{};
    Uint8* bytes = nullptr;
    Uint32 size = 0;
    if (!SDL_LoadWAV(path.string().c_str(), &spec, &bytes, &size)) return {};
    std::vector<float> clip;
    if (spec.channels == 1 && spec.freq == Music::kRate && spec.format == SDL_AUDIO_S16LE &&
        size >= 4 && size <= 2 * Music::kRate && size % 2 == 0) {
        clip.resize(size / 2);
        for (std::size_t i = 0; i < clip.size(); ++i) {
            const auto v = static_cast<std::int16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));
            clip[i] = v / 32768.0f;
        }
    }
    SDL_free(bytes);
    return clip;
}

}  // namespace

Foley::Foley() {
    sounds_[Stone] = contact(0.16f, 112, 715, 0.55f, 0.6f);
    sounds_[Timber] = contact(0.24f, 85, 222, 0.24f, 0.3f);
    sounds_[Sand] = contact(0.18f, 67, 165, 1.1f, 0.8f);
    sounds_[Iron] = contact(0.25f, 131, 919, 0.34f, 0.4f);
    sounds_[Gear] = contact(0.06f, 397, 2187, 0.66f, 0.1f);
    sounds_[Latch] = contact(0.22f, 203, 1830, 0.32f, 0.15f);
    sounds_[Shot] = contact(0.31f, 54, 113, 0.88f, 2.4f);
    sounds_[Blast] = contact(0.73f, 39, 74, 0.52f, 1.85f);
    sounds_[Strike] = contact(0.16f, 108, 584, 0.87f, 1.4f);
    sounds_[Stop] = contact(0.34f, 51, 274, 0.47f, 1.1f);
}

int Foley::load(const std::filesystem::path& directory) {
    constexpr const char* files[] = {"stone.wav", "timber.wav", "sand.wav", "latch.wav", "gear.wav"};
    int count = 0;
    voices_ = {};
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        layers_[i] = read_layer(directory / files[i]);
        if (!layers_[i].empty()) ++count;
    }
    return count;
}

void Foley::trigger(Cue cue, float gain, int delay) {
    // Slightly different contact speeds with no adjacent repeats. The
    // dry sound and any optional texture share a start sample and pitch.
    constexpr float rates[] = {1.0f, 0.94f, 1.08f, 0.985f, 1.04f, 0.91f, 1.025f};
    const float rate = rates[variants_[cue]++ % std::size(rates)];
    const float start = -static_cast<float>(delay);
    voices_[voice_++ % voices_.size()] = {&sounds_[cue], start, rate, gain};
    if (cue < layers_.size() && !layers_[cue].empty())
        voices_[voice_++ % voices_.size()] = {&layers_[cue], start, rate, gain * 0.85f};
}

Foley::Area Foley::area(const DataSegment& ds) {
    if (!(ds.u16(ds_addr::kLevelDescriptor + 8) & 1)) return Area::Quiet;  // title / interlude
    switch (ds.u16(ds_addr::kLevelDescriptor + 0x23)) {
        case 0xB5: return Area::Mine;
        case 0xC7: return Area::Forest;
        case 0xD5: return Area::Waste;
        case 0xE7: return Area::Keep;
        default: return Area::Quiet;
    }
}

void Foley::play(int id, const DataSegment& ds) {
    const auto region = area(ds);
    if (region == Area::Quiet) return;
    switch (id) {
        case 0xBD: case 0xAE:  // alternating walk and run contacts
        case 0xAB: case 0xBE: {
            const bool run = id == 0xAB || id == 0xBE;
            const Cue surface = region == Area::Forest ? Timber : region == Area::Waste ? Sand :
                                region == Area::Keep ? Iron : Stone;
            trigger(surface, run ? 0.255f : 0.18f);
            if (run) trigger(Gear, 0.046f, 1030);
            break;
        }
        case 0x93: case 0x92: trigger(Gear, 0.098f); break;  // draw / post-shot action
        case 0x97: trigger(Gear, 0.057f); break;  // pull up
        case 0xAD: case 0xB3: {
            const Cue impulse = id == 0xAD ? Shot : Blast;
            trigger(impulse, id == 0xAD ? 0.42f : 0.51f);
            // A close reflection in the tunnels, a longer return in the keep.
            if (region == Area::Mine || region == Area::Keep) {
                const int delay = region == Area::Mine ? 2310 : 3910;
                trigger(impulse, 0.095f, delay);
                trigger(impulse, 0.048f, delay * 2 + 587);
            }
            break;
        }
        case 0x8E: trigger(Strike, 0.20f); break;
    }
}

void Foley::reset() {
    voices_ = {};
    variants_ = {};
    doors_ = {};
    collapse_ = {};
    rolling_ = breaking_ = false;
    room_ = Area::Quiet;
    level_ = -1;
    wind_ = {};
    phase_ = motion_ = travel_gain_ = debris_gain_ = drift_ = 0;
    seed_ = 0x17CE;
}

void Foley::update(const Game& game, bool travelling) {
    const auto& m = game.machine();
    const auto& ds = m.ds;
    room_ = ds.u16(0x380) ? area(ds) : Area::Quiet;
    if (room_ == Area::Quiet || level_ != game.level_id() || x_ != game.camera_x() || y_ != game.camera_y()) {
        level_ = game.level_id();
        x_ = game.camera_x();
        y_ = game.camera_y();
        doors_ = {};
        collapse_ = {};
        breaking_ = false;
    }
    rolling_ = travelling && room_ != Area::Quiet;
    if (room_ == Area::Quiet) return;

    // Destructible doors fracture instead of sliding. Collision opens
    // before the debris spawns. Only moving fragments sustain the rumble.
    bool debris = false;
    for (int s = 0; s < static_cast<int>(doors_.size()) * 2; s += 2) {
        auto& door = doors_[s / 2];
        const bool live = s < ds.s16(ds_addr::kActorEnd) && ds.field(field::kScriptSeg, s);
        const int type = live ? ds.field(field::kType, s) : -1;
        const auto px = ds.field(field::kX, s), py = ds.field(field::kY, s);
        if (type == 0x0A && m.pixel_class(px, py)) {
            door = {px, py};
        } else {
            if (type == 0x0A && door.x == px && door.y == py) {
                collapse_ = door;
                trigger(Latch, 0.24f);
            }
            door = {};
        }
        if (type == 0x1F && collapse_.x >= 0 && std::abs(px - collapse_.x) < 112 &&
            std::abs(py - collapse_.y) < 112) debris = true;
    }
    if (breaking_ && !debris) {
        trigger(Stop, 0.20f);
        collapse_ = {};
    }
    breaking_ = debris;
}

void Foley::mix(float* out, int frames, float effects, float ambience) {
    for (auto& v : voices_) {
        if (!v.clip) continue;
        for (int i = 0; i < frames; ++i) {
            if (v.cursor < 0) {
                ++v.cursor;
                continue;
            }
            const auto k = static_cast<std::size_t>(v.cursor);
            if (k + 1 >= v.clip->size()) {
                v.clip = nullptr;
                break;
            }
            const float f = v.cursor - static_cast<float>(k);
            const float value = effects * v.gain * std::lerp((*v.clip)[k], (*v.clip)[k + 1], f);
            out[2 * i] += value;
            out[2 * i + 1] += value;
            v.cursor += v.rate;
        }
    }

    // Interpolate the spectrum of a single continuous noise field. Changing
    // rooms never starts an additional loop or crosses a recorded seam.
    const float air = room_ == Area::Waste ? 0.050f : room_ == Area::Quiet ? 0.0f : 0.014f;
    const float rain = room_ == Area::Forest ? 0.028f : 0.0f;
    const float rumble = room_ == Area::Mine ? 0.21f : room_ == Area::Keep ? 0.14f : 0.0f;
    auto& w = wind_;
    for (int i = 0; i < frames; ++i) {
        const float n = noise(seed_);
        w.low += 0.011f * (n - w.low);
        w.mid += 0.075f * (n - w.mid);
        w.high += 0.48f * (n - w.high);
        w.air += 0.00016f * (air - w.air);
        w.rain += 0.00016f * (rain - w.rain);
        w.rumble += 0.00016f * (rumble - w.rumble);
        drift_ += 0.097f / kRate;
        if (drift_ >= 1) drift_ -= 1;
        const float bed = (w.low * w.rumble + (w.mid - w.low) * w.air) *
                          (0.82f + 0.18f * std::sin(kTau * drift_));
        const float drops = (w.high - w.mid) * w.rain;
        travel_gain_ += 0.008f * ((rolling_ ? 1.0f : 0.0f) - travel_gain_);
        debris_gain_ += 0.002f * ((breaking_ ? 1.0f : 0.0f) - debris_gain_);
        float fx = debris_gain_ * (0.95f * w.low + 0.13f * w.mid + 0.022f * n);
        if (travel_gain_ > 0.0001f) {
            motion_ += 8.4f / kRate;
            if (motion_ >= 1) motion_ -= 1;
            const float pulse = std::sin(kTau * motion_);
            phase_ += (127 + 8 * pulse) / kRate;
            if (phase_ >= 1) phase_ -= 1;
            const float drive = 0.089f * std::sin(kTau * phase_) + 0.034f * std::sin(kTau * 3 * phase_);
            fx += travel_gain_ * (0.80f + 0.20f * pulse) * (drive + 0.17f * w.mid + 0.04f * pulse * w.high);
        }
        out[2 * i] += ambience * (bed + drops) + effects * fx;
        out[2 * i + 1] += ambience * (bed + 0.75f * drops + 0.25f * noise(seed_) * w.rain) + effects * fx;
    }
}

}  // namespace bt
