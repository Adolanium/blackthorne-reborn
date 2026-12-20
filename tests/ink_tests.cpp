#include <algorithm>
#include <cstdio>

#include "render/ink.h"

namespace {

using bt::Image;
constexpr std::uint32_t dark = 0xff000000u, light = 0xffffffffu;
int failures = 0;

void check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

Image enlarged(const Image& image) {
    Image result;
    bt::ink4x(image, result);
    return result;
}

Image turn(const Image& image) {
    Image result;
    result.resize(image.height, image.width);
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            result.pixels[x * result.width + result.width - y - 1] = image.pixels[y * image.width + x];
    return result;
}

bool exact(const Image& image) {
    const auto out = enlarged(image);
    if (out.width != image.width * 4 || out.height != image.height * 4) return false;
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x)
            if (out.pixels[y * out.width + x] != image.pixels[y / 4 * image.width + x / 4]) return false;
    return true;
}

void test_pixel_boundaries() {
    Image image;
    check(exact(image), "empty frame");
    image.resize(1, 1);
    image.pixels[0] = 0x7f5c2329u;
    check(exact(image), "single colour or alpha changed");
    image.resize(16, 13);
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            image.pixels[y * image.width + x] = x < 8 ? dark : light;
    check(exact(image) && exact(turn(image)), "straight boundary moved");
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            image.pixels[y * image.width + x] = ((x + y) & 1) ? dark : light;
    check(exact(image), "checkerboard dither became diagonal stripes");
}

void test_strokes() {
    Image image;
    image.resize(13, 13);
    image.pixels[6 * 13 + 6] = light;
    const auto dot = enlarged(image);
    check(std::count(dot.pixels.begin(), dot.pixels.end(), light) >= 12, "one-pixel highlight lost its centre");

    for (int x = 0; x < 13; ++x) image.pixels[x * 13 + x] = light;
    const auto stroke = enlarged(image);
    for (int x = 8; x < 44; ++x) {
        const int i = x * stroke.width + x;
        check(stroke.pixels[i] == light && stroke.pixels[i - 1] == light && stroke.pixels[i + 1] == light,
              "a one-pixel diagonal pinched at a corner");
        check(stroke.pixels[i + 4] == dark, "stroke bled past its outline");
    }
    check(std::any_of(stroke.pixels.begin(), stroke.pixels.end(), [](auto c) { return c != light && c != dark; }),
          "diagonal had no intermediate edge coverage");

    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            image.pixels[y * image.width + x] = (x + 2 * y < 18) ? dark : light;
    const auto slope = enlarged(image);
    for (int x = 16; x < 32; ++x) {
        // Cell centres map to (4x+2, 4y+2), so x + 2y = 17.5 lands
        // on the output boundary X + 2Y = 76.
        const int edge = (37 - x / 2) * slope.width + x;
        check(slope.pixels[edge] != dark && slope.pixels[edge] != light, "shallow contour still has a step");
    }
}

void test_symmetry() {
    Image image;
    image.resize(43, 37);
    constexpr std::uint32_t palette[] = {dark, dark, light, light, 0xff203a9bu, 0xff233e9fu, 0xfff0a036u, 0xff924600u};
    std::uint32_t rng = 31;
    for (auto& pixel : image.pixels) {
        rng = 1664525 * rng + 1013904223;
        pixel = palette[rng >> 29];
    }
    const auto out = enlarged(image);
    check(turn(out).pixels == enlarged(turn(image)).pixels, "direction of traversal affected the reconstructed edges");
    bt::ink4x(image, image);
    check(image.pixels == out.pixels, "in-place reconstruction changed the result");
}

}  // namespace

int main() {
    test_pixel_boundaries();
    test_strokes();
    test_symmetry();
    return failures ? 1 : 0;
}
