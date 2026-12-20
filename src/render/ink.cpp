#include "render/ink.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace bt {
namespace {

using Pixel = std::uint32_t;

// A few low-bit differences in the same shade should not break a contour.
bool alike(Pixel a, Pixel b) { return ((a ^ b) & 0xfff0f0f0u) == 0; }

int distance(Pixel a, Pixel b) {
    auto channel = [&](int shift) { return std::abs(int((a >> shift) & 255) - int((b >> shift) & 255)); };
    return channel(16) + 2 * channel(8) + channel(0) + 2 * channel(24);
}

// Interpolate two pairs of 8-bit channels at once, including alpha.
template<unsigned Coverage>
Pixel mix(Pixel a, Pixel b) {
    auto pair = [](Pixel x, Pixel y) {
        constexpr Pixel mask = 0x00ff00ff;
        return ((((x & mask) * (8 - Coverage) + (y & mask) * Coverage + 0x00040004) >> 3) & mask);
    };
    return pair(a, b) | (pair(a >> 8, b >> 8) << 8);
}

// A cut runs inward from one corner of the source pixel. Coverage is
// the fraction of each destination square crossed by the contour.
void ramp(Pixel* corner, int along, int across, Pixel from, Pixel to) {
    corner[0] = corner[along] = to;
    corner[2 * along] = corner[across] = mix<6>(from, to);
    corner[3 * along] = corner[across + along] = mix<2>(from, to);
}

// The candidate stroke connects the two pixels beside this corner. Check
// how its sides continue beyond the junction before choosing a slope.
template<int X>
void cut(Pixel* corner, int dy, const Pixel* src, int row, Pixel ink, bool crossing) {
    const Pixel c = *src;
    if (alike(c, ink)) return;
    const bool across = alike(src[X], c), down = alike(src[row], c);
    if (crossing && !(across && down)) return;
    const bool nearX = alike(src[X - row], c), nearY = alike(src[row - X], c);
    if (nearX != nearY && across && down && !crossing) {
        // A shallow edge crosses the far half of the pixel. Requiring
        // continuity on both axes keeps this footprint disjoint from
        // any other corner cut, even on one-pixel-wide strokes.
        if (nearY) ramp(corner, X, dy, c, ink);
        else ramp(corner, dy, X, c, ink);
    } else if (crossing || (nearX && nearY)) {
        corner[0] = ink;
        corner[X] = corner[dy] = mix<4>(c, ink);
    } else if (across || down) {
        // Ease a square turn while keeping the middle of the pixel intact.
        corner[0] = mix<6>(c, ink);
        corner[X] = corner[dy] = mix<1>(c, ink);
    } else if (alike(src[X], ink) && alike(src[row], ink)) {
        // Keep twelve full samples of an isolated sparkle or pupil.
        corner[0] = mix<3>(c, ink);
    }
}

// Visit each 2x2 junction once. Straight boundaries need no work. Where
// both diagonals are possible, connect the thin feature and leave repeated
// checkerboard dithering alone. The same decision serves both sides.
void contours(const Pixel* row, int w, Pixel* out, int stride) {
    for (int x = 1; x + 2 < w; ++x) {
        const Pixel a = row[x], b = row[x + 1], c = row[w + x], d = row[w + x + 1];
        if ((a == b && c == d) || (a == c && b == d)) continue;
        bool back = alike(a, d), forward = alike(b, c);
        if (!back && !forward) {
            // Link two tones of one stroke only when their colour change
            // is small compared with the contrast across it.
            const int ad = distance(a, d), bc = distance(b, c);
            if (3 * std::min(ad, bc) >= std::max(ad, bc)) continue;
            back = ad < bc;
            forward = !back;
        }
        Pixel* joint = out + 4 * x + 3;
        if (forward) {
            const Pixel ink = mix<4>(b, c);
            if (!alike(a, b) && !alike(a, c)) cut<-1>(joint, -stride, row + x, -w, ink, back);
            if (!alike(d, b) && !alike(d, c)) cut<1>(joint + stride + 1, stride, row + w + x + 1, w, ink, back);
        }
        if (back) {
            const Pixel ink = mix<4>(a, d);
            if (!alike(b, a) && !alike(b, d)) cut<1>(joint + 1, -stride, row + x + 1, -w, ink, forward);
            if (!alike(c, a) && !alike(c, d)) cut<-1>(joint + stride, stride, row + w + x, w, ink, forward);
        }
    }
}

}  // namespace

void ink4x(const Image& src, Image& dst) {
    if (&src == &dst) {
        Image result;
        ink4x(src, result);
        dst = std::move(result);
        return;
    }
    const int w = src.width, h = src.height;
    dst.width = 4 * w;
    dst.height = 4 * h;
    dst.pixels.resize(static_cast<std::size_t>(dst.width) * dst.height);
    if (!w || !h) return;
    for (int y = 0; y < h; ++y) {
        const Pixel* row = src.pixels.data() + y * w;
        Pixel* block = dst.pixels.data() + 4 * y * dst.width;
        for (int x = 0; x < w; ++x)
            std::fill_n(block + 4 * x, 4, row[x]);
        for (int i = 1; i < 4; ++i)
            std::copy_n(block, dst.width, block + i * dst.width);
        // Both rows of destination blocks and one source neighbour on
        // either side are needed to classify a junction.
        if (y >= 2 && y + 1 < h) contours(row - w, w, block - dst.width, dst.width);
    }
}

}  // namespace bt
