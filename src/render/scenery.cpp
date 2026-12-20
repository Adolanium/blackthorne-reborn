#include "render/relief.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace bt::relief {
namespace {

// All joints, fractures and grain are anchored in map coordinates. Panning
// or exposing more cells at the sides must not change the stonework.
float variation(int x, int y, int lane = 0) {
    unsigned v = unsigned(x) * 0xa511e9b3u + unsigned(y) * 0x63d83595u + unsigned(lane) * 0xb5297a4du;
    v = (v ^ (v >> 16)) * 0x7feb352du;
    v = (v ^ (v >> 15)) * 0x846ca68bu;
    return float((v ^ (v >> 16)) & 65535) / 65535.f;
}

Vec3 saturate(Vec3 c) {
    return {std::min(c.x, 1.f), std::min(c.y, 1.f), std::min(c.z, 1.f)};
}

bool solid(int code) { return code == 1 || code == 5 || code == 7 || code == 8; }

// Intersect a convex face with a plane. The maximum stone is the intersection
// of 24 bisectors and four starting edges, plus two optional splits.
struct Polygon {
    std::array<Vec3, 30> points;
    int size = 0;
    void add(Vec3 p) { points[size++] = p; }
    void cut(Vec3 normal, float limit) {
        if (!size) return;
        Polygon next;
        Vec3 a = points[size - 1];
        float da = dot(a, normal) - limit;
        for (int i = 0; i < size; ++i) {
            const Vec3 b = points[i];
            const float db = dot(b, normal) - limit;
            if ((da < 0 && db > 0) || (da > 0 && db < 0)) next.add(a + (b - a) * (da / (da - db)));
            if (db <= 0) next.add(b);
            a = b;
            da = db;
        }
        size = next.size;
        std::copy_n(next.points.begin(), size, points.begin());
    }
};

// The live tile mask handles the sub-tile contour in the fragment pass.
// Clip the mesh against the actual material boundaries too, so a triangle
// on a cavern wall cannot cross onto a door, torch or adjacent water tile.
class Terrain {
public:
    Terrain(const View& view, Mesh& mesh)
        : v(view), m(*view.scene.machine), out(mesh), origin{float(v.x), float(v.y), 0},
          x0(v.x >> 3), y0(v.y >> 3), cols(((v.x + v.width - 1) >> 3) - x0 + 1),
          rows(((v.y + v.height - 1) >> 3) - y0 + 1), blocks(cols * rows) {
        for (int y = y0; y < y0 + rows; ++y)
            for (int x = x0; x < x0 + cols; ++x) classify(x, y);
    }

    void build();

private:
    struct Block {
        Vec3 color{};
        bool surface = false, ore = false;
    };
    const View& v;
    const Machine& m;
    Mesh& out;
    Vec3 origin;
    int x0, y0, cols, rows;
    std::vector<Block> blocks;
    bool interior = false;

    std::uint16_t cell(int x, int y) const {
        return m.cell(static_cast<std::uint16_t>(x >> 4), static_cast<std::uint16_t>(y >> 4));
    }
    TileRef quadrant(std::uint16_t word, int x, int y) const {
        const int address = m.ds.u16(Machine::kMetatileTable) + (word & 1023) * 8 + (x & 1) * 2 + (y & 1) * 4;
        return {m.map_u16(static_cast<std::uint16_t>(address))};
    }
    int index(int x, int y) const { return (y - y0) * cols + x - x0; }
    int visible(int x, int y) const {
        x -= v.x;
        y -= v.y;
        if (x < 0 || x >= v.width || y < 0 || y >= v.height) return -1;
        const int i = y * v.width + x;
        return v.terrain[i] == Front || v.terrain[i] == FrontCover ? i : -1;
    }
    void classify(int x, int y);
    void facet(Vec3 a, Vec3 b, Vec3 c, Material mat);
    void wall(int u, int w);
    void plate(Polygon poly, Vec3 pigment, int u, int w);
    void bark(int x, int y);
    void knot(int x, int y);
    void shelf(int x, int y);
    void vein(int x, int y);
    bool post(int x, int y);
    void walls();
};

// The ore and swinging doors share a colour bank. Only the rock-bearing
// metatiles get raised silver facets. Frame and hardware remain untouched.
bool ore_cell(int id) {
    switch (id) {
    case 0x20: case 0x3e: case 0x44: case 0x58: case 0x6a: case 0x72: case 0x87:
    case 0x88: case 0x92: case 0x9b: case 0x9c: case 0xe3: case 0xec:
    case 0x177: case 0x17f: case 0x180: case 0x181:
        return true;
    default: return false;
    }
}

void Terrain::classify(int x, int y) {
    if (x < 0 || y < 0 || x >= 2*m.ds.u16(Machine::kMapWidth) || y >= 2*m.ds.u16(Machine::kMapHeight)) return;
    const auto word = cell(x * 8, y * 8);
    const int code = word >> 10;
    if (code != 0 && !solid(code)) return;
    const auto tile = quadrant(word, x, y);
    constexpr int row[] = {5, 2, 5, 4};
    const bool ore = v.area == 0 && tile.palette_row() == 4 && ore_cell(word & 1023);
    if (tile.palette_row() != row[v.area] && !ore) return;
    if (v.area == 0 && ((word & 1023) == 0xab || (word & 1023) == 0xb7)) return;
    if (v.area == 2 && !code && post(8*x,8*y)) return;

    // Weight sunlit pigment more than deep seams. The source decides which
    // face is stone, even for non-colliding overhangs. Preserve small details
    // such as hanging moss, embossed gold and the blue-black city silhouettes.
    Vec3 sum{};
    float weight = 0;
    int count = 0, other = 0;
    for (int j = y * 8; j < y * 8 + 8; ++j) {
        for (int i = x * 8; i < x * 8 + 8; ++i) {
            const int p = visible(i, j);
            if (p < 0) continue;
            const Vec3 c = rgb(v.tiles.pixels[p]);
            const bool warm = v.area == 0 || v.area == 2;
            if ((warm && (c.y > c.x || c.z > c.x)) || (!warm && c.x > c.z)) {
                ++other;
                continue;
            }
            const float intensity = std::max({c.x, c.y, c.z});
            const float w = .12f + intensity;
            weight += w;
            sum += c * w;
            ++count;
        }
    }
    if ((!count && !other) || (!ore && other > count / 4)) return;
    const Vec3 color = count ? sum / weight : rgb(0x251919);
    blocks[index(x, y)] = {color,true,ore};
}

void Terrain::facet(Vec3 a, Vec3 b, Vec3 c, Material mat) {
    const int l = std::max(x0, int(std::floor(std::min({a.x,b.x,c.x}) / 8)));
    const int r = std::min(x0 + cols - 1, int(std::floor(std::max({a.x,b.x,c.x}) / 8)));
    const int t = std::max(y0, int(std::floor(std::min({a.y,b.y,c.y}) / 8)));
    const int d = std::min(y0 + rows - 1, int(std::floor(std::max({a.y,b.y,c.y}) / 8)));
    if (l > r || t > d) return;
    const Vec3 n = cross(b - a, c - a);
    if (std::abs(n.z) < .0001f) return;
    if (n.z < 0) std::swap(b,c);
    bool complete = true;
    for (int y = t; y <= d; ++y)
        for (int x = l; x <= r; ++x)
            complete &= blocks[index(x,y)].surface;
    if (complete) {
        out.tri(a-origin,b-origin,c-origin,mat);
        return;
    }
    for (int y = t; y <= d; ++y) {
        for (int x = l; x <= r;) {
            if (!blocks[index(x,y)].surface) { ++x; continue; }
            const int left = x++;
            while (x <= r && blocks[index(x,y)].surface) ++x;
            Polygon poly;
            poly.add(a); poly.add(b); poly.add(c);
            poly.cut({-1,0,0}, float(-8 * left));
            poly.cut({1,0,0}, float(8 * x));
            poly.cut({0,-1,0}, float(-8 * y));
            poly.cut({0,1,0}, float(8 * y + 8));
            for (int j = 2; j < poly.size; ++j) {
                const auto p = poly.points[0], q = poly.points[j-1], s = poly.points[j];
                if (cross(q-p,s-p).z > .0001f) out.tri(p-origin,q-origin,s-origin,mat);
            }
        }
    }
}

// Construct the fracture network in a sheared, anisotropic plane. Shared
// bisectors give neighbours matching boundaries, including across camera
// cuts. The keep replaces geological joints with staggered dressed courses.
struct Bed {
    float width, height, slope;
    bool folded = false;
    Vec3 project(Vec3 p) const {
        const float x = p.x*width, y = p.y*height-x*slope;
        if (!folded) return {x,y,0};
        // Fold the whole formation before cutting the individual splinters.
        // Shared corners follow the same displacement through each fold.
        const float dx = 6.3f*std::sin(y*.057f+x*.019f) + 3.2f*std::sin(y*.081f-x*.031f);
        const float dy = 9.6f*std::sin(x*.051f+y*.024f) + 4.3f*std::cos(x*.082f-y*.043f);
        return {x+dx,y+dy,0};
    }
};
constexpr Bed beds[] = {{25.f,17.7f,.24f,true}, {}, {23.f,8.5f,.064f}, {19,11,0}};
constexpr Bed rubble{18.f,17.f,.23f};

Vec3 seed(int x, int y) {
    return {float(x) + .13f + .74f * variation(x,y,1), float(y) + .13f + .74f * variation(x,y,2), 0};
}

Polygon fracture(int x, int y) {
    const Vec3 p = seed(x,y);
    Polygon cell;
    for (Vec3 delta : {Vec3{-2,-2,0}, Vec3{2,-2,0}, Vec3{2,2,0}, Vec3{-2,2,0}}) cell.add(p+delta);
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            if (!dx && !dy) continue;
            const Vec3 other = seed(x + dx, y + dy);
            cell.cut(other - p, dot(other - p, (other + p) * .5f));
        }
    }
    return cell;
}

Polygon ashlar(int x, int y) {
    Polygon cell;
    const float left = float(x) + .5f * float(y & 1) + .18f * variation(x,y,3);
    const float right = float(x+1) + .5f * float(y & 1) + .18f * variation(x+1,y,3);
    const float top = float(y), bottom = float(y+1);
    const float a = .02f + .104f * variation(x,y,4), b = .025f + .082f * variation(x,y,5);
    cell.add({left+a,top}); cell.add({right-b,top});
    cell.add({right,top+b}); cell.add({right,bottom-a});
    cell.add({right-a,bottom}); cell.add({left+b,bottom});
    cell.add({left,bottom-b}); cell.add({left,top+a});
    return cell;
}

void Terrain::wall(int u, int w) {
    const Bed& bed = interior ? rubble : beds[v.area];
    const bool dressed = v.area == 3 && !interior;
    const Vec3 sample = bed.project(dressed ? Vec3{float(u)+.5f+.5f*float(w&1),float(w)+.5f} : seed(u,w));
    const int i = int(std::floor(sample.x / 8)), j = int(std::floor(sample.y / 8));
    Vec3 pigment{};
    float total = 0;
    for (int y = std::max(y0, j-4); y <= std::min(y0+rows-1, j+4); ++y) {
        for (int x = std::max(x0, i-4); x <= std::min(x0+cols-1, i+4); ++x) {
            const auto& block = blocks[index(x,y)];
            if (!block.surface) continue;
            const float dx = float(8*x+4) - sample.x, dy = float(8*y+4) - sample.y;
            const float weight = 1.f / (18 + dx*dx + dy*dy);
            pigment += block.color * weight;
            total += weight;
        }
    }
    if (!total) return;
    Polygon poly = dressed ? ashlar(u,w) : fracture(u,w);
    if (poly.size < 3) return;
    for (int k = 0; k < poly.size; ++k) poly.points[k] = bed.project(poly.points[k]);
    // Major plates break along a second family of fault planes. Splitting
    // only some plates leaves broad faces among clusters of small shards.
    if (!dressed && !interior && variation(u,w,12) < (bed.folded ? .46f : .56f)) {
        const float shear = .88f - 1.74f*variation(u,w,13);
        const float strike = bed.folded ? .82f : .29f;
        const Vec3 fault = variation(u,w,14)<.45f ? Vec3{1,shear} : Vec3{bed.slope+shear*strike,1};
        const float limit = dot(sample,fault) + (variation(u,w,15)-.5f)*bed.height*.55f;
        Polygon sliver = poly;
        sliver.cut(fault,limit);
        poly.cut(-fault,-limit);
        if (variation(u,w,16)<.46f) {
            Polygon chip = sliver;
            const Vec3 transverse{fault.y,-fault.x,0};
            const float at = dot(sample,transverse) - 2;
            chip.cut(transverse,at);
            sliver.cut(-transverse,-at);
            plate(chip,pigment/total,u+1491,w+297);
        }
        plate(sliver,pigment/total,u+703,w+433);
    }
    plate(poly,pigment/total,u,w);
}

void Terrain::plate(Polygon poly, Vec3 pigment, int u, int w) {
    if (poly.size < 3) return;
    const bool dressed = v.area == 3 && !interior;
    Vec3 centre{};
    for (int k = 0; k < poly.size; ++k) centre += poly.points[k];
    centre = centre / float(poly.size);
    const float wear = variation(u,w,10);
    const float depth = v.area==0 ? std::clamp(.32f + .45f*std::sin(centre.x*.061f + centre.y*.038f)
                        + .37f*std::cos(centre.y*.079f-centre.x*.026f),0.f,1.f) : 0;
    const float crown = interior ? -9.6f + wear*2.3f : dressed ? .65f + wear * 1.5f :
                        v.area==0 ? -1.f + wear*5.15f - 3.2f*depth : -1.95f + wear * 5.4f;
    const float tilt = dressed ? .024f : v.area==0 ? .42f : .28f;
    const Vec3 slope{(variation(u,w,8)-.5f)*tilt, (variation(u,w,9)-.5f)*tilt, 0};
    const float tone = variation(u,w,11);
    const Vec3 light = pigment * (.95f + .57f * tone - .56f*depth);
    const Vec3 color = saturate(light + (v.area == 0 ? rgb(0x1b181d) + rgb(0x1a1109)*(wear*(1-depth)) :
                                        v.area == 2 ? rgb(0x29190d) : interior ? rgb(0x101726) : rgb(0x182133)));
    const float roughness = dressed ? .49f : .76f;
    const Material face{color, roughness};
    const Material split{color * (dressed ? .69f : .62f+tone*.34f), .8f};
    const Material seam{color * (.32f+tone*.32f), .94f};
    // A recessed foot, a fractured shoulder and an inset crown. The two
    // adjacent edges meet at the same irregular chip on each corner.
    struct Rim { Vec3 foot, shoulder, top; };
    auto rim = [&](Vec3 p, float chip) {
        const Vec3 axis = p - centre;
        const float front = std::clamp(crown + dot(axis,slope),interior ? -10.f : -2.f-depth*1.76f,interior ? -6.5f : 4.9f);
        const float retreat = dressed ? .1f + chip*.07f : .055f + chip*.26f;
        const Vec3 foot = p + Vec3{0,0,interior ? -13.8f : -5.2f};
        const float setback = std::max(foot.z+.1f,front - .59f - 1.5f*chip);
        const Vec3 shoulder = centre + axis * (1.f - retreat * .28f) + Vec3{0,0,setback};
        const Vec3 top = centre + axis * (1.f - retreat) + Vec3{0,0,front - chip * (dressed ? .12f : .83f)};
        return Rim{foot, shoulder, top};
    };
    const Vec3 crest = centre + Vec3{0,0,crown + (dressed ? .06f : .38f)};
    Rim a = rim(poly.points[poly.size-1],variation(u,w,poly.size+19));
    auto side = [&](const Rim& b) {
        facet(a.foot, b.foot, a.shoulder, seam);
        facet(a.shoulder, b.foot, b.shoulder, split);
        facet(a.shoulder, b.shoulder, b.top, split);
        facet(a.shoulder, b.top, a.top, face);
        facet(a.top, b.top, crest, face);
        a = b;
    };
    for (int k = 0; k < poly.size; ++k) {
        const Vec3 p = poly.points[k], q = poly.points[(k+poly.size-1)%poly.size];
        if (!dressed && dot(p-q,p-q) > 52.f) {
            const float cut = .2f + .49f*variation(u,w,60+k);
            side(rim(q + (p-q)*cut,variation(u,w,k+80)*.35f));
            if (variation(u,w,k+100)<.78f)
                side(rim(q + (p-q)*(cut+.122f),.8f + .27f*variation(u,w,k+120)));
        }
        side(rim(p,variation(u,w,k+20)));
    }
}

Vec3 burl(int x, int y) {
    return {float(x*48+13) + 22*variation(x,y,174), float(y*64+16) + 32*variation(x,y,175), 0};
}

// Bark follows long, twisting grain instead of the short fractures in
// stone. Adjacent fibres move together, then swell around the same knots.
void Terrain::bark(int x, int y) {
    const auto& block = blocks[index(x,y)];
    if (!block.surface) return;
    const bool left = x == x0 || !blocks[index(x-1,y)].surface;
    const bool right = x == x0+cols-1 || !blocks[index(x+1,y)].surface;
    const bool end = y+1 < y0+rows && !blocks[index(x,y+1)].surface;
    for (int col = 2*x - (left ? 2 : 0); col < 2*x+2 + (right ? 2 : 0); ++col) {
        auto path = [](int i, float h) {
            const float u = float(i)*4 + 3.24f*(variation(i,0)-.5f);
            const Vec3 axis = burl(int(std::floor(u/48)),int(std::floor(h/64)));
            const float dx = u-axis.x, dy = h-axis.y;
            const float ring = std::max(0.f,1.f-dx*dx/188.f-dy*dy/288.f);
            const float twist = 4.42f*std::sin(h*.043f+u*.076f) + 1.84f*std::cos(h*.12f-u*.114f)
                              + 2.3f*std::sin(.017f*u-h*.091f+std::sin(u*.121f));
            return u + twist + (dx*.82f+dy*.51f)*ring*ring;
        };
        const float depth = variation(col,7);
        auto loop = [&](float h, float roll) {
            const float l = path(col,h), r = path(col+1,h), width = r-l;
            const float swell = std::sin(h*.052f + r*.19f) + .55f*std::cos(h*.097f - l*.15f)
                              + .54f*std::cos(h*.076f+r*.065f);
            const float z = .48f + 1.55f*swell + depth*1.3f - roll;
            const float split = .46f + .36f*depth;
            return std::array<Vec3,5>{{{l-.42f,h,z-1.82f-depth*2.31f}, {l+width*.14f,h,z-.32f},
                {l+width*.38f,h,z+.6f}, {l+width*split,h,z}, {r+.47f,h,z-2.1f-depth*3.15f}}};
        };
        const float moss = .5f + .5f*std::sin(float(col)*.92f + float(y)*.38f);
        const Vec3 color = saturate(block.color * (.57f + .45f*depth) +
                                    rgb(0x252239)*(1-moss) + rgb(0x1c402c)*moss);
        auto a = loop(float(8*y),0);
        auto strip = [&](float offset, float roll, float shade) {
            const auto b = loop(float(8*y)+offset,roll);
            constexpr float grain[] = {.43f,.89f,1.f,.58f};
            for (int k = 0; k < 4; ++k) {
                const Material face{color*(grain[k]*shade),.57f};
                facet(a[k],a[k+1],b[k+1],face);
                facet(a[k],b[k+1],b[k],face);
            }
            a = b;
        };
        if (end) {
            // Roll each rib under the original canopy at its own height.
            // The live mask retains the exact broken edge of the branches.
            const float lip = 1.45f + 4.1f*variation(col,y,21);
            strip(lip,-.56f,1);
            strip(lip+1.16f,.89f,.72f);
            strip(8,4.4f,.5f);
        } else {
            strip(4,0,1);
            strip(8,0,1);
        }
    }
}

// A sparse scar with an asymmetric raised lip where the grain forks.
void Terrain::knot(int x, int y) {
    if (variation(x,y,170) < .843f) return;
    const float size = .54f + .63f*variation(x,y,171);
    const float angle = variation(x,y,172)-.5f;
    const Vec3 centre = burl(x,y);
    const Vec3 heart = centre+Vec3{angle*size,size,4.73f};
    auto loop = [&](float t) {
        const float s = std::sin(t), c = std::cos(t);
        const Vec3 a{(4.8f*c + angle*12.f*s + 1.89f*s*s - 1.8f*c*s)*size, s*11.8f*size, 0};
        return std::array<Vec3,5>{{centre+a*1.48f+Vec3{0,0,-1.91f},
            centre+a*.95f+Vec3{0,0,3.3f+s*1.32f},centre+a*.69f+Vec3{0,0,4.61f+s*.78f},
            centre+a*.41f+Vec3{0,size,5.29f},centre+a*.18f+Vec3{0,size,5.07f}}};
    };
    constexpr std::uint32_t tones[]{0x222632,0x303846,0x2d2f42,0x403952};
    auto a = loop(0);
    for (int i = 1; i <= 16; ++i) {
        const auto b = loop(float(i)*.39269908f);
        for (int k = 0; k < 4; ++k) {
            const Material mat{rgb(tones[k]),.59f};
            facet(a[k],b[k],b[k+1],mat);
            facet(a[k],b[k+1],a[k+1],mat);
        }
        facet(a[4],b[4],heart,{rgb(0x110d22),.75f});
        a = b;
    }
}

// The thin sandstone supports use the same bank as broad rock walls.
// Measure an uninterrupted shaft in the coverage mask before fluting it.
bool Terrain::post(int x, int y) {
    int l = 8, r = 0;
    Vec3 tint{};
    for (int j = 0; j < 8; ++j) {
        int first = 8, end = 0, count = 0;
        for (int i = 0; i < 8; ++i) {
            const int p = visible(x+i,y+j);
            if (p < 0) continue;
            first = std::min(first,i);
            end = i+1;
            ++count;
            tint += rgb(v.tiles.pixels[p]);
        }
        if (count < 2 || count > 5 || count != end-first || (j && (first != l || end != r))) return false;
        l = first;
        r = end;
    }
    const Vec3 color = saturate(tint/float(8*(r-l))*1.45f + rgb(0x361c07));
    const Vec3 o = Vec3{float(x+l),float(y),0} - origin;
    const float w = float(r-l);
    const Vec3 steps[] = {{0,0,-2},{w*.12f,0,.67f},{w*.36f,0,1.04f},
                          {w*.69f,0,.91f},{w*.9f,0,.32f},{w,0,-2.f}};
    constexpr float facets[] = {.73f,.96f,.86f,.56f,.39f};
    for (int k = 0; k < 5; ++k) {
        const Vec3 a = o + steps[k], b = o + steps[k+1], h{0,8,0};
        out.quad(a,b,b+h,a+h,{color*facets[k],.45f});
        if ((y&31) == 0) {
            const Vec3 offset{0,1.25f,.32f}, bevel{0,.45f,0};
            out.quad(a,b,b+offset,a+offset,{color*.75f,.5f});
            out.quad(a+offset,b+offset,b+offset+bevel,a+offset+bevel,{color*.43f,.67f});
        }
    }
    return true;
}

// Fit raised ore to the original silver inclusions. Samples on both sides
// of a tile boundary contribute to the same vertex, even on a broken seam.
void Terrain::vein(int x, int y) {
    auto point = [&](int i, int j) {
        float luma = 0;
        for (int h = j-1; h <= j; ++h) {
            for (int w = i-1; w <= i; ++w) {
                const int p = visible(w,h);
                if (p < 0) continue;
                const Vec3 c = rgb(v.tiles.pixels[p]);
                if (c.y>=c.x && c.z>=c.x*.88f && c.y>c.z*.93f)
                    luma += std::min(.25f,c.y*.42f);
            }
        }
        const float z = -1.9f + std::sqrt(luma)*8.32f + variation(i,j,72)*.36f;
        return Vec3{float(i),float(j),z} - origin;
    };
    for (int j=y; j<y+8; j+=2) {
        for (int i=x; i<x+8; i+=2) {
            const Vec3 a=point(i,j), b=point(i+2,j), c=point(i+2,j+2), d=point(i,j+2);
            const float h=(a.z+b.z+c.z+d.z)*.25f;
            if (h<.8f) continue;
            const Material ore{rgb(0x838b8b)*(.5f + .081f*h),.48f,.42f};
            out.quad(a,b,c,d,ore);
        }
    }
}

// Cut a shallow, worn profile along exposed collision edges. The narrow
// back edge shares the original landing line. Separate panels retain the
// slant of a timber bridge or the broken lip of a rock shelf.
void Terrain::shelf(int x, int y) {
    const auto word = cell(x,y);
    const int row = quadrant(word,0,0).palette_row();
    if ((v.area == 0 && row != 5 && row != 2) || (v.area == 1 && row < 2) ||
        (v.area == 2 && row != 5 && row != 6) || (v.area == 3 && row != 4)) return;
    const bool boards = (v.area == 0 && row == 2) || (v.area == 1 && row == 6);
    if (!boards) {
        int opaque = 0;
        for (int i = 0; i < 16; ++i) opaque += visible(x+i,y-6)>=0;
        if (opaque >= 14 && y >= v.y+6 && quadrant(cell(x,y-1),0,1).palette_row()==row) return;
    }
    const float wear = boards ? .11f : v.area == 3 ? .3f : 1.f;
    Vec3 pigment{};
    float weight = 0;
    for (int j = y; j < y+3; ++j) {
        for (int i = x; i < x+16; ++i) {
            const int p = visible(i,j);
            if (p < 0) continue;
            const Vec3 c = rgb(v.tiles.pixels[p]);
            const float w = .04f + std::max({c.x,c.y,c.z});
            pigment += c*w;
            weight += w;
        }
    }
    if (!weight) return;
    constexpr Vec3 rimTint[] = {rgb(0x553522), rgb(0x36261a), rgb(0x482408), rgb(0x27324a)};
    const Vec3 color = saturate(pigment / weight * (v.area==2 ? .91f : 1.16f) + rimTint[v.area]);
    auto edge = [&](int i) {
        const float notch = variation(i,y,43)*wear;
        const float drift = (variation(i,y,44)-.5f)*wear;
        const Vec3 o = Vec3{float(i),float(y),0} - origin;
        return std::array<Vec3,6>{{
            o + Vec3{0,-2.7f, .15f},
            o + Vec3{0,-.75f + drift*.22f, 4.35f},
            o + Vec3{0,-.23f + drift*.59f, 5.68f - notch*1.14f},
            o + Vec3{0,.58f + notch*.84f, 6.2f - notch*1.38f},
            o + Vec3{0,2.77f + drift*1.92f, 4.8f - notch*.87f},
            o + Vec3{0,4.7f + drift*2.34f, boards ? 3.83f : -.45f}}};
    };
    auto a = edge(x);
    for (int i = x; i < x + 16; i += 4) {
        const auto b = edge(i+4);
        constexpr float shades[] = {.74f,.95f,1.f,.69f,.4f};
        const float fade = .83f + .17f * variation(i,y,45);
        for (int k = 0; k < 5; ++k) {
            const Material material{color * (fade*shades[k]), k == 2 ? .36f : .61f};
            out.quad(a[k],b[k],b[k+1],a[k+1],material);
        }
        if (v.area==1 && boards) {
            const Vec3 p{float(i),float(y+5),3.9f};
            const Vec3 l=p-origin, r=l+Vec3{4,0,0}, far{0,8,-1.18f};
            const Material wood{rgb(0x522d1c)*fade,.48f};
            out.quad(a[5],b[5],r,l,{rgb(0x7e4d2a),.42f});
            out.quad(l,r,r+far,l+far,wood);
            out.quad(l+far,r+far,r+Vec3{0,10,-3.51f},l+Vec3{0,10,-3.51f},{rgb(0x361910),.65f});
        }
        a = b;
    }
}

void Terrain::walls() {
    const auto bed = interior ? rubble : beds[v.area];
    const int left = int(std::floor(float(v.x)/bed.width)) - 2;
    const int right = int(std::ceil(float(v.x+v.width)/bed.width)) + 2;
    for (int u = left; u <= right; ++u) {
        const float offset = float(u) * bed.width * bed.slope;
        const int top = int(std::floor((float(v.y)+offset)/bed.height)) - 2;
        const int bottom = int(std::ceil((float(v.y+v.height)+offset)/bed.height)) + 2;
        for (int w = top; w <= bottom; ++w) wall(u,w);
    }
}

void Terrain::build() {
    if (v.area == 1) {
        for (int y = y0; y < y0+rows; ++y)
            for (int x = x0; x < x0+cols; ++x) bark(x,y);
        for (int y = v.y/64-1; y <= (v.y+v.height)/64+1; ++y)
            for (int x = v.x/48-1; x <= (v.x+v.width)/48+1; ++x) knot(x,y);
    } else walls();
    if (v.area == 0)
        for (int y = y0; y < y0+rows; ++y)
            for (int x = x0; x < x0+cols; ++x) if (blocks[index(x,y)].ore) vein(8*x,8*y);
    const int endX = std::min(v.x + v.width, m.ds.u16(Machine::kMapWidth) * 16);
    const int endY = std::min(v.y + v.height, m.ds.u16(Machine::kMapHeight) * 16);
    for (int y = std::max(v.y,0) & ~15; y < endY; y += 16) {
        for (int x = std::max(v.x,0) & ~15; x < endX; x += 16) {
            const int code = cell(x,y) >> 10;
            if (solid(code) && !solid(cell(x,y-1) >> 10)) shelf(x,y);
        }
    }
    if (v.area != 3 || !v.scene.has_background) return;
    // Recessed rubble is in a different map. Only the blue stone bank in
    // that plane can receive geometry. Leave mural and portal art intact.
    interior = true;
    std::fill(blocks.begin(),blocks.end(),Block{});
    for (int j = 0; j < v.height; ++j) {
        for (int i = 0; i < v.width; ++i) {
            const int p = j*v.width+i;
            if (v.terrain[p]!=Back && v.terrain[p]!=BackCover) continue;
            const int bx = i+v.back_x, by = j+v.back_y;
            if (bx<0 || by<0 || bx>=m.ds.u16(0x1d15)*16 || by>=m.ds.u16(0x1d17)*16) continue;
            const int off = m.ds.u16(0x25b2) + (by>>4)*m.ds.u16(0x1ca0) + (bx>>4)*2;
            const auto word = m.map_u16(static_cast<std::uint16_t>(off));
            if (quadrant(word,bx>>3,by>>3).palette_row()!=1) continue;
            auto& block = blocks[index((i+v.x)>>3,(j+v.y)>>3)];
            block.surface = true;
            block.color += rgb(v.tiles.pixels[p])/64;
        }
    }
    walls();
}

}  // namespace

void scenery(const View& view, Mesh& mesh) {
    if (!view.scene.machine || view.area < 0 || view.area > 3 || view.width <= 0 || view.height <= 0) return;
    const auto count = std::size_t(view.width) * view.height;
    if (view.terrain.size() < count || view.tiles.pixels.size() < count) return;
    Terrain(view,mesh).build();
}

}  // namespace bt::relief
