// btaudiotests <font.sf2> [DATA.DAT]. Without game data, use synthetic XMIDI.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "audio/audio.h"
#include "engine/game.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

// Two organ notes on channel 2. The first lasts one second, the second 100 ms.
bt::Archive test_archive() {
    const bt::Bytes effects = {
        'F', 'O', 'R', 'M', 0, 0, 0, 32, 'X', 'M', 'I', 'D',
        'E', 'V', 'N', 'T', 0, 0, 0, 6, 0xC2, 19, 0x92, 60, 100, 120,
        'E', 'V', 'N', 'T', 0, 0, 0, 6, 0xC2, 19, 0x92, 67, 100, 12,
    };
    const auto path = std::filesystem::temp_directory_path() /
                      ("btaudio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".dat");
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](std::uint32_t n) {
        for (int i = 0; i < 4; ++i) out.put(static_cast<char>(n >> (8 * i)));
    };
    // Use the same bank for effects and song 0. Other entries share an empty record.
    constexpr int count = 64;
    constexpr int empty = 4 + count * 4;
    u32(count);
    for (int id = 1; id <= count; ++id) u32(id == 0x13 || id == 0x22 ? empty + 4 : empty);
    u32(0);
    u32(static_cast<std::uint32_t>(effects.size()));
    out.write(reinterpret_cast<const char*>(effects.data()), effects.size());
    out.close();
    bt::Archive archive(path);
    std::filesystem::remove(path);
    return archive;
}

// Advance the offline synth at 30 Hz and check the last tick for audible output.
bool audible(bt::Music& music, int ticks) {
    constexpr int frames = bt::Music::kRate / 30;
    std::array<float, frames * 2> samples;
    for (int i = 0; i < ticks; ++i) music.render(samples.data(), frames);
    return std::any_of(samples.begin(), samples.end(), [](float s) { return std::fabs(s) > 0.0001f; });
}

constexpr int frames = bt::Music::kRate / 30;
using Block = std::array<float, 2 * frames>;

bool heard(const Block& block) {
    return std::any_of(block.begin(), block.end(), [](float s) { return std::abs(s) > 0.0001f; });
}

float channel_energy(const Block& block, int channel) {
    float energy = 0;
    for (int i = channel; i < 2 * frames; i += 2) energy += block[i] * block[i];
    return energy;
}

void test_mix(bt::Audio& audio, bt::Music& music) {
    using Kind = bt::VmEvent::Kind;
    bt::DataSegment ds;
    ds.set_u16(0x380, 1);
    ds.set_u16(0x2964, 0);
    ds.set_u16(0x1CF6, 1);  // HUD
    ds.set_u16(0x1D11, 0xB5);  // mine tileset
    ds.set_u16(0x2964 + 2 * (0xBD - 0x80), 0x3E8);  // timed contact without a DOS sound
    Block block{};
    audio.configure(true, 1, 0, 0);
    audio.render(block.data(), frames);
    check(!heard(block), "the song is audible at zero song gain");
    // The song from test_effects and this effect both use channel 2, key 60.
    audio.handle({Kind::PlaySound, 0x80}, ds);
    audio.render(block.data(), frames);
    check(heard(block), "muting music muted a MIDI effect");
    music.stop();
    audio.render(block.data(), frames);
    check(heard(block), "stopping a song silenced a held effect on the same key");
    audio.configure(true, 0, 1, 0);
    music.start();
    audio.render(block.data(), frames);
    check(heard(block), "muting effects muted music");
    audio.configure(true, 0, 0, 0);
    audio.render(block.data(), frames);
    check(!heard(block), "muting all buses left notes playing");
    music.stop();
    audio.reset();
    for (int i = 0; i < 30; ++i) audio.render(block.data(), frames);

    audio.configure(false, 1, 0, 0);
    audio.handle({Kind::PlaySound, 0xBD}, ds);
    audio.render(block.data(), frames);
    check(!heard(block), "classic mode played an optional contact");
    audio.configure(true, 1, 0, 0);
    audio.handle({Kind::PlaySound, 0xBD}, ds);
    audio.render(block.data(), frames);
    check(heard(block), "missing local pack silenced footsteps");
    const auto first = block;
    for (int i = 0; i < 8; ++i) audio.render(block.data(), frames);
    audio.handle({Kind::PlaySound, 0xBD}, ds);
    audio.render(block.data(), frames);
    check(heard(block) && first != block, "adjacent footfalls repeated");
    for (int i = 0; i < 100; ++i) audio.handle({Kind::PlaySound, 0xBD}, ds);
    audio.render(block.data(), frames);
    check(std::all_of(block.begin(), block.end(), [](float s) { return std::abs(s) < 1; }), "overlapping effects clipped");
    audio.reset();
    audio.render(block.data(), frames);
    check(!heard(block), "reset left discarded effects audible");

    // The muzzle is on the right even when the player stands at the left.
    ds.set_u16(bt::ds_addr::kActorEnd, 4);
    ds.set_field(bt::field::kType, 2, 0x05);
    ds.set_field(bt::field::kScriptSeg, 2, 1);
    ds.set_field(bt::field::kX, 2, 232);
    ds.set_u16(0x2964 + 2 * (0xAD - 0x80), 0x3E8);
    audio.handle({Kind::PlaySound, 0xAD}, ds);
    audio.handle({Kind::StopSound, 0xB3}, ds);
    audio.render(block.data(), frames);
    check(channel_energy(block, 1) > 2 * channel_energy(block, 0), "stereo shot did not follow the muzzle");
    audio.handle({Kind::StopSound, 0xAD}, ds);
    audio.render(block.data(), frames);
    check(!heard(block), "targeted stop left the shotgun playing");
}

void test_effects(bt::Audio& audio, bt::Music& music) {
    bt::DataSegment ds;
    ds.set_u16(0x37E, 0);  // music off
    ds.set_u16(0x380, 1);  // effects on
    ds.set_u16(0x2964, 0);
    ds.set_u16(0x2966, 1);
    using Kind = bt::VmEvent::Kind;

    audio.handle({Kind::PlaySound, 0x80}, ds);
    check(audible(music, 3), "no effect with music turned off");
    audio.handle({Kind::PlaySound, 0x81}, ds);
    check(!audible(music, 60), "interrupted MIDI effect still audible after both notes should have ended");

    audio.handle({Kind::PlaySound, 0x80}, ds);
    audio.handle({Kind::StopSound, 0x81}, ds);
    check(audible(music, 3), "stopping an unrelated sound cancelled the current effect");
    ds.set_u16(0x380, 0);  // disabling new sounds must still allow stops
    audio.handle({Kind::StopSound, 0x80}, ds);
    check(!audible(music, 18), "StopSound left the matching effect playing");

    ds.set_u16(0x380, 1);
    audio.handle({Kind::MidiEffect, 0}, ds);
    check(audible(music, 3), "direct MIDI effect did not start");
    audio.handle({Kind::StopAllSounds, 0}, ds);
    check(!audible(music, 18), "StopAllSounds left a MIDI effect playing");

    // The song holds a different key on the same channel as the short effect.
    ds.set_u16(0x37E, 1);
    audio.handle({Kind::MusicLoad, 0}, ds);
    audio.handle({Kind::MusicStart, 0}, ds);
    audio.handle({Kind::PlaySound, 0x81}, ds);
    check(audible(music, 1), "music and effect did not start");
    audio.handle({Kind::StopAllSounds, 0}, ds);
    check(audible(music, 18), "stopping effects silenced the song");
}

// Issue #1. Throw from below the door so the bomb travels up the wall and
// along the floor. The travel sound restarts at the corner before impact.
void test_hover_bomb(bt::Game& game, bt::Audio& audio, bt::Music& music, bool direct, bool enhanced, bool song) {
    audio.reset();
    audio.configure(enhanced, 0.8f, 0.8f, 0);
    game.boot();
    game.vm().events().clear();
    auto& ds = game.machine().ds;
    ds.set_u16(0x37E, song ? 1 : 0);
    game.load_level(0xC1, direct ? 968 : 856, direct ? 316 : 396);
    int starts = 0, stop = -1, opened = -1;
    float near_energy = 0, far_energy = 0;
    using Kind = bt::VmEvent::Kind;
    Block block{};
    // The explosion sample lasts just over two seconds from tick 162.
    const int final_tick = enhanced ? 230 : 220;
    for (int t = 0; t <= final_tick; ++t) {
        if (t == 40) {
            check((game.machine().cell(62, 19) >> 10) != 0, "door must be closed before the throw");
            ds.set_u16(0x1CB0, 0);  // select the first inventory slot
            ds.set_u16(0x1CB2, 5);  // hover bomb
        }
        game.set_input(t >= 40 && t < 44 ? bt::Game::kUseItem : 0);
        game.tick();
        for (const auto& event : game.vm().events()) {
            if (event.id == 0x81 && event.kind == Kind::PlaySound) ++starts;
            if (event.id == 0x81 && event.kind == Kind::StopSound) stop = t;
            audio.handle(event, ds);
        }
        game.vm().events().clear();
        audio.update(game);
        if (opened < 0 && (game.machine().cell(62, 19) >> 10) == 0) opened = t;
        // Inspect the MIDI channel alone for the original issue. For the
        // enhanced route, check the complete mix with no ambience masking it.
        if (enhanced) audio.render(block.data(), frames);
        else music.render(block.data(), frames);
        if (!direct && t == 140) check(heard(block), "hover bomb was silent in motion");
        if (!direct && enhanced && !song) {
            // Compare equal spans before and after the bomb rounds the
            // solid ledge, away from the initial throw and final explosion.
            const float energy = channel_energy(block, 0) + channel_energy(block, 1);
            if (t >= 72 && t < 96) near_energy += energy;
            if (t >= 131 && t < 155) far_energy += energy;
        }
        if (enhanced && !song && t == stop)
            check(channel_energy(block, 1) > channel_energy(block, 0), "breach was not localized at the door");
        if (t == final_tick) check(heard(block) == song, song ? "door silenced music" : "hover bomb still audible after impact");
    }
    check(starts == (direct ? 0 : 2), "unexpected number of hover bomb travel cues");
    check(stop == (direct ? 52 : 162) && opened == stop + 3, "bomb stop and door opening did not match the route");
    if (!direct && enhanced && !song)
        check(far_energy > 0 && far_energy < near_energy * .65f, "travel did not recede behind the ledge");
}

void test_contacts(bt::Game& game) {
    game.boot();
    game.load_level(0xC1, 856, 396);
    auto& m = game.machine();
    // Keep the contact material fixed and remove only the reflecting walls.
    // The first milliseconds must match. Later returns should disappear.
    bt::Foley enclosed, open;
    enclosed.update(game, false);
    const auto row = static_cast<std::uint16_t>((m.ds.field(bt::field::kY, 0) - 8) / 16);
    for (std::uint16_t x = 0; x < m.ds.u16(bt::Machine::kMapWidth); ++x) m.set_cell(x, row, 0);
    open.update(game, false);
    enclosed.play(0xBD, m.ds);
    open.play(0xBD, m.ds);
    Block a{}, b{};
    enclosed.mix(a.data(), frames, 1, 0);
    open.mix(b.data(), frames, 1, 0);
    check(heard(a) && std::equal(a.begin(), a.begin() + 512, b.begin()), "room processing changed the foot attack");
    check(a != b, "walls did not reflect the foot contact");
    enclosed.reset();
    a.fill(0);
    enclosed.mix(a.data(), frames, 1, 0);
    check(!heard(a), "discarding a room left a contact reflection playing");
}

void test_waterfall(bt::Game& game, bt::Audio& audio) {
    game.boot();
    audio.configure(true, 0, 0, 1);
    Block samples{};
    // The first waterfall is left of the thrower. The second is to the
    // right of the entrance in the next room. No music or effects are mixed.
    for (int room = 0; room < 2; ++room) {
        game.load_level(0xC1, room ? 1064 : 856, room ? 316 : 396);
        audio.reset();
        audio.update(game);
        for (int t = 0; t < 25; ++t) audio.render(samples.data(), frames);
        check(channel_energy(samples, room) > channel_energy(samples, 1 - room) * 1.25f,
              "waterfall did not move with the camera and listener");
    }
    audio.configure(true, 0, 0, 0);
    audio.render(samples.data(), frames);
    check(!heard(samples), "waterfall bypassed the ambience control");
    audio.configure(false, 0, 0, 1);
    audio.update(game);
    audio.render(samples.data(), frames);
    check(!heard(samples), "classic mode played room ambience");
}

// Leave the room during the second leg of a throw. No StopSound is delivered
// to the mixer here, so only lifecycle tracking can release the rolling voice.
void test_interrupted_throw(bt::Game& game, bt::Audio& audio) {
    audio.reset();
    game.boot();
    auto& ds = game.machine().ds;
    ds.set_u16(0x37E, 0);
    Block block{};
    for (bool enhanced : {false, true}) {
        game.load_level(0xC1, 856, 396);
        game.vm().events().clear();
        audio.configure(!enhanced, 0.8f, 0, 0);
        for (int t = 0; t < 125; ++t) {
            if (t == 40) {
                ds.set_u16(0x1CB0, 0);
                ds.set_u16(0x1CB2, 5);
            }
            game.set_input(t >= 40 && t < 44 ? bt::Game::kUseItem : 0);
            game.tick();
            for (const auto& ev : game.vm().events()) audio.handle(ev, ds);
            game.vm().events().clear();
            if (t == 112) audio.configure(enhanced, 0.8f, 0, 0);
            audio.update(game);
            audio.render(block.data(), frames);
        }
        check(heard(block), "changing sound modes silenced the travelling bomb");
        game.start_level(0xCC);
        audio.update(game);
        for (int i = 0; i < 30; ++i) audio.render(block.data(), frames);
        check(!heard(block), "a travelling bomb continued after room unload");
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path data = argc > 2 ? argv[2] : "";
    if (!data.empty() && (!std::filesystem::exists(data) || !std::filesystem::exists(data.parent_path() / "BTHORNE.EXE"))) {
        std::printf("SKIP: original game files missing from %s\n", data.parent_path().string().c_str());
        return 77;
    }
    const auto archive = data.empty() ? test_archive() : bt::Archive(data);
    bt::Music music(archive);
    bt::Audio audio(archive);
    if (argc < 2 || !music.open_offline(argv[1])) {
        std::printf("FAIL: cannot load the test SoundFont\n");
        return 1;
    }
    audio.music = &music;
    if (data.empty()) {
        test_effects(audio, music);
        test_mix(audio, music);
    } else {
        for (bool enhanced : {false, true}) {
            for (bool direct : {true, false}) {
                bt::Game game(archive, data.parent_path() / "BTHORNE.EXE");
                test_hover_bomb(game, audio, music, direct, enhanced, false);
            }
        }
        bt::Game game(archive, data.parent_path() / "BTHORNE.EXE");
        test_contacts(game);
        test_waterfall(game, audio);
        test_interrupted_throw(game, audio);
        test_hover_bomb(game, audio, music, false, true, true);
    }
    return failures ? 1 : 0;
}
