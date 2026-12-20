#pragma once

#include "render/renderer.h"

namespace bt {

// Four times the width and height. Each call reconstructs one page in
// isolation so the same pose always produces the same outlines.
void ink4x(const Image& src, Image& dst);

}  // namespace bt
