#pragma once

#include "engine/game.h"

namespace bt {

inline bool water_cell(const Machine& m, int x, int y) {
    if (m.ds.u16(ds_addr::kLevelDescriptor + 0x25) != 0xb7) return false;
    const auto cell = m.cell(static_cast<std::uint16_t>(x >> 4), static_cast<std::uint16_t>(y >> 4)) & 0x3ff;
    // Both the falling columns and their broken crests use the live blue
    // palette. The centre column is present only on the wider curtains.
    return cell == 0x164 || cell == 0x166 || cell == 0x169 || cell == 0x16d || cell == 0x18a || cell == 0x18b ||
           cell == 0x110 || cell == 0x111 || cell == 0x113 || cell == 0x114 ||
           cell == 0x13a || cell == 0x13b || cell == 0x14f || cell == 0x150;
}

} // namespace bt
