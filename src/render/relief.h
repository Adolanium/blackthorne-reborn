#pragma once

#include "render/renderer.h"

#include <cmath>
#include <span>

namespace bt::relief {

// Playfield coordinates in native pixels, y down, +z towards the viewer.
// The active floor surface meets the actor at z=0. Normals point outwards.
struct Vec3 {
    float x = 0, y = 0, z = 0;
    constexpr Vec3 operator+(Vec3 v) const { return {x+v.x,y+v.y,z+v.z}; }
    constexpr Vec3 operator-(Vec3 v) const { return {x-v.x,y-v.y,z-v.z}; }
    constexpr Vec3 operator-() const { return {-x,-y,-z}; }
    constexpr Vec3 operator*(float s) const { return {x*s,y*s,z*s}; }
    constexpr Vec3 operator/(float s) const { return *this*(1.f/s); }
    Vec3& operator+=(Vec3 v) { return *this = *this+v; }
};
constexpr float dot(Vec3 a, Vec3 b) {return a.x*b.x + a.y*b.y + a.z*b.z;}
constexpr Vec3 cross(Vec3 a, Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline Vec3 normalize(Vec3 v) {float l = std::sqrt(dot(v,v)); return l > 1.e-6f ? v/l : Vec3{0,0,1};}
constexpr Vec3 rgb(std::uint32_t c) { return Vec3{float((c>>16)&255),float((c>>8)&255),float(c&255)}/255.f; }

struct Material {
    Vec3 color; // sRGB [0..1]
    float roughness = .65f, metal = 0, emission = 0;
};
struct Vertex { Vec3 position, normal; Material material; };
struct Mesh {
    std::vector<Vertex> vertices;
    void tri(Vertex a, Vertex b, Vertex c) {
        vertices.push_back(a); vertices.push_back(b); vertices.push_back(c);
    }
    void tri(Vec3 a, Vec3 b, Vec3 c, Material m) {
        const auto n = normalize(cross(b-a,c-a));
        tri({a,n,m},{b,n,m},{c,n,m});
    }
    void quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Material m) {
        tri(a,b,c,m); tri(a,c,d,m);
    }
};

enum Layer : std::uint8_t { Empty, Back, Front, BackCover, FrontCover, Sprite, Text };
struct View {
    const Scene& scene;
    const Image& page;  // width x height playfield, without shake, no HUD
    const Image& tiles; // same without sprites or text
    std::span<const std::uint8_t> layers, terrain; // page and tiles, one Layer per pixel
    int width, height, x, y, back_x, back_y, shift, level, area, phase;
};
class PosePack;
bool figures(const View& view, Mesh& mesh, std::span<std::uint8_t> replace, const PosePack* poses = nullptr);
void scenery(const View& view, Mesh& mesh);
void fixtures(const View& view, Mesh& mesh);

} // namespace bt::relief
