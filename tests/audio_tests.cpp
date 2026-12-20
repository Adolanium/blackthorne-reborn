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
void test_hover_bomb(bt::Game& game, bt::Audio& audio, bt::Music& music) {
    game.boot();
    game.vm().events().clear();
    auto& ds = game.machine().ds;
    ds.set_u16(0x37E, 0);
    game.load_level(0xC1, 856, 396);
    for (int t = 0; t <= 220; ++t) {
        if (t == 40) {
            check((game.machine().cell(62, 19) >> 10) != 0, "door must be closed before the throw");
            ds.set_u16(0x1CB0, 0);  // select the first inventory slot
            ds.set_u16(0x1CB2, 5);  // hover bomb
        }
        game.set_input(t >= 40 && t < 44 ? bt::Game::kUseItem : 0);
        game.tick();
        for (const auto& event : game.vm().events()) audio.handle(event, ds);
        game.vm().events().clear();
        const bool playing = audible(music, 1);
        if (t == 140) check(playing, "hover bomb was silent in motion");
        if (t == 220) check(!playing, "hover bomb still audible after impact");
    }
    check((game.machine().cell(62, 19) >> 10) == 0, "bomb did not open the door");
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path data = argc > 2 ? argv[2] : "";
    if (!data.empty() && (!std::filesystem::exists(data) || !std::filesystem::exists(data.parent_path() / "BTHORNE.EXE"))) {
        std::printf("SKIP: original game files missing from %s\n", data.parent_path().string().c_str());
        return 77;
    }
    const auto archive = data.empty() ? test_archive() : bt::Archive(data);
    bt::Audio audio(archive);
    bt::Music music(archive);
    if (argc < 2 || !music.open_offline(argv[1])) {
        std::printf("FAIL: cannot load the test SoundFont\n");
        return 1;
    }
    audio.music = &music;
    if (data.empty()) {
        test_effects(audio, music);
    } else {
        bt::Game game(archive, data.parent_path() / "BTHORNE.EXE");
        test_hover_bomb(game, audio, music);
    }
    return failures ? 1 : 0;
}
