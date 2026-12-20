#pragma once

#include <SDL3/SDL.h>

#include <vector>

#include "engine/game.h"

namespace bt {

// Gamepad layout: d-pad / left stick move, A jump, X fire, Y draw/holster,
// B use item, LB/RB cycle items, RT run, LT shoot backward, Start = Enter,
// Back = Esc.
inline std::uint16_t read_gamepad(SDL_Gamepad* pad) {
    using G = bt::Game;
    if (!pad) return 0;
    auto button = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(pad, b); };
    const int lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), ly = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    constexpr int kDead = 12000;
    std::uint16_t bits = 0;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || lx < -kDead) bits |= G::kLeft;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || lx > kDead) bits |= G::kRight;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_UP) || ly < -kDead) bits |= G::kUp;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ly > kDead) bits |= G::kDown;
    if (button(SDL_GAMEPAD_BUTTON_SOUTH)) bits |= G::kJump;
    if (button(SDL_GAMEPAD_BUTTON_WEST)) bits |= G::kFire;
    if (button(SDL_GAMEPAD_BUTTON_NORTH)) bits |= G::kGun;
    if (button(SDL_GAMEPAD_BUTTON_EAST)) bits |= G::kUseItem;
    if (button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) bits |= G::kItemPrev;
    if (button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) bits |= G::kItemNext;
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000) bits |= G::kRun;
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000) bits |= G::kShootBack;
    if (button(SDL_GAMEPAD_BUTTON_START)) bits |= G::kEnter;
    if (button(SDL_GAMEPAD_BUTTON_BACK)) bits |= G::kEscape;
    return bits;
}

// Keyboard bindings: settings.ini can override them with lines such as
// "key.jump=Space,Left Ctrl" (SDL key names, several keys per action).
struct Binding {
    const char* name;
    std::uint16_t bit;
    std::vector<SDL_Scancode> keys;
};

inline std::vector<Binding> default_bindings() {
    using G = bt::Game;
    return {
        {"left", G::kLeft, {SDL_SCANCODE_LEFT}},
        {"right", G::kRight, {SDL_SCANCODE_RIGHT}},
        {"up", G::kUp, {SDL_SCANCODE_UP}},
        {"down", G::kDown, {SDL_SCANCODE_DOWN}},
        {"fire", G::kFire, {SDL_SCANCODE_F}},
        {"shoot_back", G::kShootBack, {SDL_SCANCODE_R}},
        {"jump", G::kJump, {SDL_SCANCODE_SPACE}},
        {"run", G::kRun, {SDL_SCANCODE_D}},
        {"gun", G::kGun, {SDL_SCANCODE_S}},
        {"use_item", G::kUseItem, {SDL_SCANCODE_E}},
        {"item_prev", G::kItemPrev, {SDL_SCANCODE_LEFTBRACKET}},
        {"item_next", G::kItemNext, {SDL_SCANCODE_RIGHTBRACKET}},
        {"enter", G::kEnter, {SDL_SCANCODE_RETURN}},
        {"menu", G::kEscape, {SDL_SCANCODE_ESCAPE}},
        {"give_up", G::kPause, {SDL_SCANCODE_P}},
    };
}

inline std::uint16_t read_controls(const std::vector<Binding>& bindings, const bool* k) {
    std::uint16_t bits = 0;
    for (const Binding& b : bindings)
        for (SDL_Scancode key : b.keys)
            if (k[key]) bits |= b.bit;
    return bits;
}

}  // namespace bt
