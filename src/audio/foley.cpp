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

// Keep the main impulse near the centre even at a screen edge. Short
// room returns and the hiss of water can occupy the wider stereo field.
float position(const DataSegment& ds, int x) {
    return std::clamp((x - ds.s16(0x1B4E) - 128) / 320.f, -.4f, .4f);
}

int source_x(const DataSegment& ds, int type) {
    for (int s = 0; s < std::min<int>(ds.s16(ds_addr::kActorEnd), 0x28); s += 2) {
        if (ds.field(field::kScriptSeg, s) && ds.field(field::kType, s) == type)
            return ds.field(field::kX, s);
    }
    return ds.s16(0x1B4E) + 128;
}

// The supplied samples carry the familiar attack and mechanical timing.
// Add a short, wide-band crack and a descending low-frequency pressure
// wave. The breach has a slower envelope with a second, diffuse surge.
std::vector<float> pressure(bool breach) {
    std::vector<float> clip(static_cast<std::size_t>((breach ? 1.54f : .69f) * kRate));
    std::uint32_t seed = breach ? 1831 : 15329;
    float low = 0, mid = 0, phase = 0, output = 0;
    for (std::size_t i = 0; i < clip.size(); ++i) {
        const float t = static_cast<float>(i) / kRate;
        const float n = noise(seed);
        low += .028f * (n - low);
        mid += .36f * (n - mid);
        const float snap = std::exp(-t * (breach ? 29 : 53));
        const float body = std::exp(-t * (breach ? 6 : 14));
        const float attack = std::min(1.f, 3100 * t);
        phase += (breach ? 39 + 65 * snap : 59 + 113 * snap) * kTau / kRate;
        const float crack = snap * (.49f * (n - mid) + .97f * mid);
        const float weight = (body - snap) * (.55f * std::sin(phase) + 1.92f * low);
        const float surge = breach ? .53f * std::exp(-12 * std::abs(t - .136f)) : 0;
        const float air = (body + surge) * (2.75f * low + .54f * mid);
        output += .61f * (attack * (crack + weight + air) - output);
        clip[i] = output;
    }
    return clip;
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
    sounds_[Shot] = pressure(false);
    sounds_[Blast] = pressure(true);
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

void Foley::trigger(Cue cue, float gain, int delay, float pan) {
    // Slightly different contact speeds with no adjacent repeats. The
    // dry sound and any optional texture share a start sample and pitch.
    constexpr float rates[] = {1.0f, 0.94f, 1.08f, 0.985f, 1.04f, 0.91f, 1.025f};
    const float rate = rates[variants_[cue]++ % std::size(rates)];
    const float start = -static_cast<float>(delay);
    const int owner = cue == Shot ? 0xAD : cue == Blast ? 0xB3 : 0;
    voices_[voice_++ % voices_.size()] = {&sounds_[cue], start, rate, gain, pan, 1, 0, owner};
    if (cue < layers_.size() && !layers_[cue].empty())
        voices_[voice_++ % voices_.size()] = {&layers_[cue], start, rate, gain * 0.85f, pan};
    if (!owner) return;
    for (int side = 0; side < 2; ++side) {
        const auto& wall = walls_[side];
        if (wall.gain == 0) continue;
        const float direction = side ? .73f : -.73f;
        const float distance = static_cast<float>(wall.delay) * (1 - direction * pan);
        voices_[voice_++ % voices_.size()] = {
            &sounds_[cue], -distance, rate * .95f, gain * wall.gain, direction, .12f, 0, owner
        };
    }
}

void Foley::stop(int id) {
    for (auto& voice : voices_)
        if (voice.owner && voice.owner == id) voice = {};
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

Foley::Source Foley::play(int id, const DataSegment& ds) {
    const auto region = area(ds);
    if (region == Area::Quiet) return {};
    const float player = position(ds, ds.field(field::kX, 0));
    switch (id) {
        case 0xBD: case 0xAE:  // alternating walk and run contacts
        case 0xAB: case 0xBE: {
            const bool run = id == 0xAB || id == 0xBE;
            const Cue surface = region == Area::Forest ? Timber : region == Area::Waste ? Sand :
                                region == Area::Keep ? Iron : Stone;
            trigger(surface, run ? 0.255f : 0.18f, 0, player);
            if (run) trigger(Gear, 0.046f, 1030, player);
            break;
        }
        case 0x93: case 0x92: trigger(Gear, 0.098f, 0, player); break;  // draw / post-shot action
        case 0x97: trigger(Gear, 0.057f, 0, player); break;  // pull up
        case 0xAD: case 0xB3: {
            // Localize the muzzle or explosion, including backward shots.
            const bool shot = id == 0xAD;
            const float pan = position(ds, source_x(ds, shot ? 0x05 : 0x04));
            trigger(shot ? Shot : Blast, shot ? .76f : .70f, 0, pan);
            return {pan, shot ? .73f : .58f};
        }
        case 0x8E: trigger(Strike, 0.20f, 0, position(ds, source_x(ds, 0x06))); break;
    }
    return {};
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
    water_ = {};
    walls_ = {};
    fragments_ = 0;
    travel_pan_ = door_pan_ = 0;
    phase_ = motion_ = travel_gain_ = debris_gain_ = drift_ = 0;
    seed_ = 0x17CE;
}

void Foley::acoustics(const Game& game) {
    const auto& m = game.machine();
    const auto& ds = m.ds;
    const int listener = ds.field(field::kX, 0);
    const int ear = ds.field(field::kY, 0) - 8;
    walls_ = {};
    if (room_ == Area::Mine || room_ == Area::Keep) {
        // The near wall returns a short, loud reflection. Check the live
        // collision map each tick so an open door no longer reflects sound.
        for (int side = 0; side < 2; ++side) {
            const int sign = side ? 1 : -1;
            for (int d = 8; d <= 256; d += 8) {
                const int cell = m.pixel_class(static_cast<std::uint16_t>(listener + d * sign),
                                               static_cast<std::uint16_t>(ear));
                if (cell != 1 && cell != 2) continue;
                const int base = room_ == Area::Keep ? 1420 : 680;
                walls_[side] = {base + 12 * d, .34f / (1 + .006f * d)};
                break;
            }
        }
    }

    water_.target = 0;
    if (room_ != Area::Mine || ds.u16(ds_addr::kLevelDescriptor + 0x25) != 0xB7) return;
    // Count visible running-water cells, not blue pixels or a room number.
    // A wide curtain produces one diffuse source; crossing the basin shifts
    // the balance continuously between the listener's left and right.
    float weight = 0, balance = 0;
    for (int ty = y_ >> 4; ty < (y_ + 224) >> 4; ++ty) {
        for (int tx = x_ >> 4; tx < (x_ + 256) >> 4; ++tx) {
            const auto cell = m.cell(static_cast<std::uint16_t>(tx), static_cast<std::uint16_t>(ty)) & 0x3FF;
            if (cell != 0x164 && cell != 0x166 && cell != 0x169 && cell != 0x16D && cell != 0x18B) continue;
            const int cx = tx * 16 + 8;
            const float dx = (cx - listener) / 95.f, dy = (ty * 16 + 8 - ear) / 148.f;
            const float level = 1 / (1 + dx * dx + dy * dy);
            weight += level;
            balance += level * std::clamp(position(ds, cx) + .23f * dx, -.65f, .65f);
        }
    }
    if (weight > 0) {
        water_.direction = balance / weight;
        water_.target = .17f * std::min(weight / 9, 1.f);
    }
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
        fragments_ = 0;
    }
    rolling_ = travelling && room_ != Area::Quiet;
    if (rolling_) travel_pan_ = position(ds, source_x(ds, 0x19));
    acoustics(game);
    if (room_ == Area::Quiet) return;

    // Destructible doors fracture instead of sliding. Collision opens
    // before the debris spawns. Only moving fragments sustain the rumble.
    int debris = 0;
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
                door_pan_ = position(ds, door.x);
                trigger(Latch, 0.33f, 0, door_pan_);
            }
            door = {};
        }
        if (type == 0x1F && collapse_.x >= 0 && std::abs(px - collapse_.x) < 112 &&
            std::abs(py - collapse_.y) < 112) ++debris;
    }
    if (breaking_ && !debris) {
        trigger(Stop, 0.31f, 0, door_pan_);
        collapse_ = {};
    } else if (debris && debris < fragments_) {
        // One settling sound per group, even when several fragments vanish
        // in the same tick. A room change clears ownership without a stop.
        trigger(Strike, .055f + .023f * (fragments_ - debris), 0, door_pan_);
    }
    fragments_ = debris;
    breaking_ = debris != 0;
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
            const float sample = std::lerp((*v.clip)[k], (*v.clip)[k + 1], f);
            v.filtered += v.damping * (sample - v.filtered);
            const float value = effects * v.gain * v.filtered;
            out[2 * i] += value * (1 - v.pan);
            out[2 * i + 1] += value * (1 + v.pan);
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
        const float debris = debris_gain_ * (0.95f * w.low + 0.13f * w.mid + 0.022f * n);
        float travel = 0;
        if (travel_gain_ > 0.0001f) {
            motion_ += 8.4f / kRate;
            if (motion_ >= 1) motion_ -= 1;
            const float pulse = std::sin(kTau * motion_);
            phase_ += (127 + 8 * pulse) / kRate;
            if (phase_ >= 1) phase_ -= 1;
            const float drive = 0.089f * std::sin(kTau * phase_) + 0.034f * std::sin(kTau * 3 * phase_);
            travel = travel_gain_ * (0.80f + 0.20f * pulse) * (drive + 0.17f * w.mid + 0.04f * pulse * w.high);
        }
        auto& water = water_;
        const float foam = noise(seed_);
        water.wash += .043f * (foam - water.wash);
        water.spray += .43f * (foam - water.spray);
        water.spread += .22f * (noise(seed_) - water.spread);
        water.gain += .00023f * (water.target - water.gain);
        water.pan += .00031f * (water.direction - water.pan);
        const float flow = water.gain * (1.36f * water.wash + .42f * water.spray);
        const float width = .23f * water.spread * water.gain + flow * water.pan;
        const float fx = effects * (travel + debris);
        const float side = effects * (travel * travel_pan_ + debris * door_pan_);
        out[2 * i] += ambience * (bed + drops + flow - width) + fx - side;
        out[2 * i + 1] += ambience * (bed + .75f * drops + .25f * foam * w.rain + flow + width) + fx + side;
    }
}

}  // namespace bt
