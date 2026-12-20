#include "game/controls.h"

#include <array>
#include <cstdio>

int main() {
    using G = bt::Game;
    const auto bindings = bt::default_bindings();
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_E] = true;
    if (bt::read_controls(bindings, keys.data()) != G::kUseItem) return 1;
    keys[SDL_SCANCODE_E] = false;
    keys[SDL_SCANCODE_D] = keys[SDL_SCANCODE_RIGHT] = true;
    if (bt::read_controls(bindings, keys.data()) != (G::kRun | G::kRight)) return 1;

    if (!SDL_Init(SDL_INIT_GAMEPAD)) return 1;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const auto id = SDL_AttachVirtualJoystick(&desc);
    auto* pad = id ? SDL_OpenGamepad(id) : nullptr;
    if (!pad) {
        std::fprintf(stderr, "virtual gamepad: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    auto* stick = SDL_GetGamepadJoystick(pad);
    bool ok = true;
    auto check = [&](int expected) {
        SDL_UpdateGamepads();
        const auto actual = bt::read_gamepad(pad);
        if (actual != expected) {
            std::fprintf(stderr, "expected %x, got %x\n", expected, actual);
            ok = false;
        }
    };
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_EAST, true);
    check(G::kUseItem);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_EAST, false);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, 11000);
    check(0);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, 28000);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
    check(G::kRight | G::kRun);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_WEST, true);
    check(G::kFire);
    SDL_CloseGamepad(pad);
    SDL_DetachVirtualJoystick(id);
    SDL_Quit();
    return ok ? 0 : 1;
}
