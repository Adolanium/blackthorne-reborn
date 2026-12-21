#include "render/relief.h"
#include "render/pose_pack.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <vector>

namespace bt::relief {
namespace {

// The animation VM can move, replace, hide and mirror individual parts.
// Reconstruct their *displayed* coverage in the same order as draw_parts.
// Invisible ink, an overlapping effect, a caption or another actor must
// never become part of the model or be erased along with it.
struct Sample {
    std::uint8_t owner = 0, ink = 0;
};
struct Bounds {
    int l = 32767, t = 32767, r = 0, b = 0, count = 0;
    void include(int x, int y) {
        l = std::min(l,x); r = std::max(r,x+1);
        t = std::min(t,y); b = std::max(b,y+1);
        ++count;
    }
};
struct Actor {
    Bounds box;
    bool hero = false;
};

void unpack(const View& v, std::vector<Sample>& samples, std::array<Actor,21>& cast) {
    const Machine& machine = *v.scene.machine;
    const auto& ds = machine.ds;
    std::array<std::uint8_t,128> owner{};
    for (int s = 0; s < std::min<int>(40,ds.s16(ds_addr::kActorEnd)); s += 2) {
        if (!ds.field(field::kScriptSeg,s)) continue;
        const int bank = ds.field(0x19DA,s);
        if (bank >= 32 || (bank & 1)) continue;
        // The hero, armoured guards, prisoners, grunts and rock beasts.
        // Doors, hazards, pickups and HUD parts retain their own renderer.
        const int id = ds.field(0x1152,bank);
        if (id < 0x42 || id > 0x46) continue;
        const int first = ds.field(0x198A,s), count = ds.field(0x19B2,s);
        if ((first & 1) || !count || first+2*count > 256) continue;
        const int index = 1+s/2;
        cast[index].hero = id == 0x42;
        std::fill_n(owner.begin()+first/2,count,static_cast<std::uint8_t>(index));
    }
    // A zero owner still wins over another part at a lower priority.
    for (int priority = 0; priority < 4; ++priority) {
        for (int p = 254; p >= 0; p -= 2) {
            const int flags = ds.field(0x452,p);
            if ((flags & 0x3C0) != (0x80 | (priority<<8))) continue;
            const int n = ds.field(0x952,p);
            if (n != 8 && n != 16 && n != 32 && n != 64) continue;
            const int left = std::int16_t(ds.field(0x552,p))-v.x;
            const int top = std::int16_t(ds.field(0x652,p))-v.y;
            if (left >= v.width || top >= v.height || left+n <= 0 || top+n <= 0) continue;
            const auto offset = ds.field(0x752,p);
            if (offset + n*n*9/8 > 65536) continue;
            const auto* raw = machine.sprite_data(ds.field(0x852,p),offset);
            if (!raw) continue;
            for (int y = std::max(0,-top); y < std::min(n,v.height-top); ++y) {
                for (int x = std::max(0,-left); x < std::min(n,v.width-left); ++x) {
                    const int col = (flags & 32) ? n-1-x : x;
                    const int i = ((col&3)*n+y)*(n/4)+(col>>2);
                    const auto ink = raw[(i>>3)*9+1+(i&7)];
                    if (!ink) continue;
                    const int at = (top+y)*v.width + left+x;
                    if (v.layers[at] == Sprite) samples[at] = {owner[p/2], ink};
                }
            }
        }
    }
    for (int y = 0; y < v.height; ++y) {
        for (int x = 0; x < v.width; ++x) {
            const auto who = samples[y*v.width+x].owner;
            if (who) cast[who].box.include(x,y);
        }
    }
}

Vec3 mix(Vec3 a, Vec3 b, float amount) { return a+(b-a)*amount; }
constexpr Material paint(std::uint32_t color, float roughness, float metal = 0) {
    return {rgb(color),roughness,metal};
}
constexpr auto shadow = paint(0x141421,.65f);
constexpr auto lock = paint(0x27212a,.42f);
constexpr auto skin = paint(0xc6704e,.57f);
constexpr auto tan = paint(0x9e4834,.62f);
constexpr auto leather = paint(0x352634,.48f);
constexpr auto steel = paint(0x747c8e,.34f,.65f);
constexpr auto gunmetal = paint(0x454055,.37f,.58f);
constexpr auto edge = paint(0xc9d0dc,.26f,.63f);

bool flesh(int i) { return i >= 12 && i <= 15; }
bool silver(int i) { return i >= 1 && i <= 3; }
bool denim(int i) { return i >= 8 && i <= 11; }

// Short sleeves, folded knees, hands passing over the face, climbing and
// tumbling all change the connectivity of the projected body. Inflate the
// current contours with separate broad and local (material) radii. Interior
// creases are shallow, the outer contour rounds all the way to the back.
struct Node {
    int ink = 0, group = 0;
    Material surface;
    float height = 0;
    Vec3 gradient;
    Vertex front;
};

// A section along a bone. Radius is measured perpendicular to its projected
// axis, depth into the screen and bend from the centre line. Vary the two
// radii independently for a flat jaw, round deltoid or compressed palm.
struct Section { float t, radius, depth, bend = 0, shade = 1; };
struct Head { int x, y, facing; };
struct Barrel { int x = 0, y = 0, direction = 0; float slope = 0; };

struct Figure {
    Mesh& mesh;
    const Bounds& box;
    bool hero;
    int w, h, stride;
    std::vector<Node> grid;
    static constexpr int border = 4;
    static constexpr float origin = 17.f;
    Figure(Mesh& out, const Actor& actor)
        : mesh(out), box(actor.box), hero(actor.hero), w(box.r-box.l), h(box.b-box.t),
          stride(w+2*border), grid(stride*(h+2*border)) {}

    Node& node(int x, int y) { return grid[(y+border)*stride+x+border]; }
    int ink(int x, int y) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return 0;
        return grid[(y+border)*stride+x+border].ink;
    }
    Vec3 point(float x, float y, float z) const { return {float(box.l)+x,float(box.t)+y,z}; }

    void sample(int x, int y, int index, std::uint32_t color) {
        auto& n = node(x,y);
        n.ink = index;
        const auto c = rgb(color);
        if (!hero || index > 15) {
            // Preserve the source hue, including flashes and blood. Smooth
            // neutral highlights on armour get a narrower specular lobe.
            const float hi = std::max({c.x,c.y,c.z}), lo = std::min({c.x,c.y,c.z});
            const bool metal = hi > .36f && hi-lo < .15f;
            n.group = metal ? 1 : (hi < .16f ? 2 : c.x > c.y*1.25f ? 3 : c.z > c.x*1.28f ? 4 : 5);
            n.surface = {mix(c,rgb(0x676678),.08f), metal ? .34f : .65f, metal ? .42f : .02f};
        } else if (flesh(index)) {
            n.group = 1;
            n.surface = {mix(c,rgb(0xe79468),.52f),.57f};
        } else if (denim(index)) {
            n.group = 2;
            n.surface = {mix(c,rgb(0x425c90),.58f),.84f};
        } else if (silver(index)) {
            n.group = 3;
            n.surface = {mix(c,rgb(0xb9b5b2),.49f),.72f};
        } else {
            n.group = 4;
            n.surface = {mix(c,rgb(0x3a2e3b),.54f),.48f};
        }
    }

    void inflate() {
        for (int y = -1; y <= h; ++y) for (int x = -1; x <= w; ++x) {
            auto& n = node(x,y);
            int density = 0, tissue = 0;
            Vec3 pigment{};
            // A tent-weighted neighbourhood gives round normals across
            // diagonal stair steps and keeps one-pixel straps and locks.
            for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
                const auto& q = node(x+i,y+j);
                if (!q.ink) continue;
                const int weight = (3-std::abs(i))*(3-std::abs(j));
                density += weight;
                if (q.group == n.group) {
                    tissue += weight;
                    if (hero) pigment += q.surface.color*float(weight);
                }
                n.gradient.x -= float(i*weight);
                n.gradient.y -= float(j*weight);
            }
            if (!n.ink) continue;
            const float value = dot(n.surface.color,{.22f,.62f,.16f});
            n.height = .42f + float(density)*.031f + float(tissue)*.015f + .32f*value;
            n.front.material = n.surface;
            if (hero) {
                // Keep the continuous underlayer behind the fitted limbs,
                // even at the brightest pixel of a fully covered patch.
                n.height *= .68f;
                n.front.material.color = mix(n.surface.color,pigment/float(tissue),.32f);
            }
        }
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            auto& n = node(x,y);
            if (!n.ink) continue;
            const float dx = node(x-1,y).height - node(x+1,y).height;
            const float dy = node(x,y-1).height - node(x,y+1).height;
            auto normal = normalize(Vec3{dx,dy,2.4f} + n.gradient*.021f);
            n.front.position = point(x+.5f,y+.5f,origin+n.height);
            n.front.normal = normal;
        }
    }

    static Vertex back(Vertex v) {
        v.position.z = 2*origin-v.position.z;
        v.normal.z = -v.normal.z;
        return v;
    }
    void face(Vertex a, Vertex b, Vertex c) {
        mesh.tri(a,b,c);
        mesh.tri(back(c),back(b),back(a));
    }
    static Vertex seam(Vertex a, Vertex b) {
        const auto n = normalize(a.normal+b.normal);
        a.position = (a.position+b.position)*.5f;
        a.normal = n;
        a.material.color = mix(a.material.color,b.material.color,.16f);
        return a;
    }
    void panel(const Node& a, const Node& b, const Node& c) {
        // Keep folds smooth inside a garment, but share a sharp edge
        // between a sleeve and skin. Split only crossing triangles.
        const Vertex va = a.front, vb = b.front, vc = c.front;
        mesh.tri(back(vc),back(vb),back(va));
        if (a.group == b.group && a.group == c.group) {
            mesh.tri(va,vb,vc);
            return;
        }
        const auto cut = [&](Vertex single, Vertex other, Vertex last) {
            mesh.tri(single,seam(single,other),seam(single,last));
            mesh.tri(other,last,seam(last,single));
            mesh.tri(other,seam(last,single),seam(other,single));
        };
        if (b.group == c.group) cut(va,vb,vc);
        else if (a.group == b.group) cut(vc,va,vb);
        else if (a.group == c.group) cut(vb,vc,va);
        else mesh.tri(va,vb,vc);
    }
    Vertex rim(const Node& in, const Node& out, Vec3 direction) const {
        // Both cells sharing this edge generate exactly the same seam.
        Vec3 normal = normalize(in.gradient+out.gradient+direction*24.f);
        float d = .36f + .14f*std::clamp(dot(normal,direction),0.f,1.f);
        if (hero) {
            // Fit the crossing to the adjoining scanlines. A straight
            // edge stays at the pixel boundary, a stair step is split
            // between its two neighbours. Keep one-pixel tips intact.
            const int dx = int(direction.x), dy = int(direction.y);
            const int x = int(in.front.position.x)-box.l;
            const int y = int(in.front.position.y)-box.t;
            auto offset = [&](int side) {
                const int u = x-dy*side, v = y+dx*side;
                if (ink(u+dx,v+dy)) return 1;
                if (!ink(u,v) && ink(u-dx,v-dy)) return -1;
                return 0;
            };
            if (x+dx >= 0 && x+dx < w && y+dy >= 0 && y+dy < h)
                d = .5f + .28f*std::clamp(offset(-1)+offset(1),-1,1);
            normal = normalize(in.gradient+out.gradient+direction*9.f);
        }
        auto pos = in.front.position+direction*d;
        pos.z = origin;
        auto mat = in.front.material;
        mat.color = mat.color*.78f;
        return {pos,normal,mat};
    }
    void shell() {
        inflate();
        constexpr Vec3 steps[] = {{1,0,0},{0,1,0},{-1,0,0},{0,-1,0}};
        for (int y = -1; y < h; ++y) for (int x = -1; x < w; ++x) {
            const Node* c[] = {&node(x,y),&node(x+1,y),&node(x+1,y+1),&node(x,y+1)};
            const int mask = !!c[0]->ink + 2*!!c[1]->ink + 4*!!c[2]->ink + 8*!!c[3]->ink;
            if (!mask) continue;
            if (mask == 15) {
                panel(*c[0],*c[1],*c[2]);
                panel(*c[2],*c[3],*c[0]);
                continue;
            }
            if (mask == 5 || mask == 10) {
                // Keep diagonally touching fingers and cloth connected.
                // Each half of the strip goes to the opposite centre.
                const int a = mask == 5 ? 0 : 1;
                if (hero && c[a]->group == c[a+2]->group) {
                    for (const int i : {a,a+2}) {
                        const auto& u = *c[i];
                        const auto& v = *c[(i+2)%4];
                        const auto& gap = *c[(i+1)%4];
                        const auto start = rim(u,gap,steps[i]);
                        const auto end = rim(v,gap,-steps[(i+1)%4]);
                        face(u.front,start,end);
                        face(u.front,end,v.front);
                    }
                    continue;
                }
                for (int i = 0; i < 4; ++i) if (c[i]->ink)
                    face(c[i]->front,rim(*c[i],*c[(i+1)%4],steps[i]),
                         rim(*c[i],*c[(i+3)%4],-steps[(i+3)%4]));
                continue;
            }
            Vertex patch[5];
            int count = 0;
            for (int i = 0; i < 4; ++i) {
                const auto& a = *c[i];
                const auto& b = *c[(i+1)%4];
                if (a.ink) patch[count++] = a.front;
                if (a.ink && !b.ink) patch[count++] = rim(a,b,steps[i]);
                if (!a.ink && b.ink) patch[count++] = rim(b,a,-steps[i]);
            }
            for (int i = 2; i < count; ++i) face(patch[0],patch[i-1],patch[i]);
        }
    }

    void loft(Vec3 a, Vec3 b, Material m, std::initializer_list<Section> shape,
              float welt = 0, Vec3 nextAxis = {}) {
        constexpr float c = .8660254f;
        constexpr std::array<float,12> cosine{1,c,.5f,0,-.5f,-c,-1,-c,-.5f,0,.5f,c};
        constexpr int count = int(cosine.size());
        const Vec3 axis = b-a;
        Vec3 side = normalize({axis.y,-axis.x,0});
        Vec3 front = normalize(cross(side,axis));
        std::array<Vertex,count> previous{}, ring{};
        for (auto s = shape.begin(); s != shape.end(); ++s) {
            const auto& lo = s == shape.begin() ? *s : *(s-1);
            const auto& hi = s+1 == shape.end() ? *s : *(s+1);
            // At a joint, share the exact end ring with the next loft.
            const bool join = s+1 == shape.end() && dot(nextAxis,nextAxis) > 0;
            if (join) {
                side = normalize({nextAxis.y,-nextAxis.x,0});
                front = normalize(cross(side,nextAxis));
            }
            const Vec3 center = join ? b : a+axis*s->t+side*s->bend;
            Material tint = m;
            tint.color = tint.color*s->shade;
            for (int i = 0; i < count; ++i) {
                const float x = cosine[i], z = cosine[(i+9)%count];
                const Vec3 radial = side*(s->radius*x)+front*(s->depth*z);
                const Vec3 across = front*(s->depth*x)-side*(s->radius*z);
                const Vec3 along = join ? nextAxis :
                                   axis*(hi.t-lo.t)+side*((hi.radius-lo.radius)*x+hi.bend-lo.bend)
                                 +front*((hi.depth-lo.depth)*z);
                ring[i] = {center+radial, normalize(cross(along,across)),tint};
                // A darker seam with a lit return follows the cloth.
                // Baking it into adjacent rings avoids a floating thread.
                if (welt && x*welt >= .5f) {
                    const float shade = x*welt > .8f ? .78f : 1.07f;
                    ring[i].material.color = tint.color*shade;
                }
            }
            if (s != shape.begin()) {
                for (int i = 0; i < count; ++i) {
                    const int j = (i+1)%count;
                    mesh.tri(previous[i],ring[i],ring[j]);
                    mesh.tri(previous[i],ring[j],previous[j]);
                }
            }
            previous = ring;
        }
    }

    void stroke(Vec3 a, Vec3 b, float start, float end, Material m, float bend = 0) {
        loft(a,b,m,{{0,.02f,.02f},{.14f,start,start,bend*.5f},
                    {.55f,(start+end)*.5f,(start+end)*.5f,bend},
                    {.90f,end,end,bend*.45f},{1,.01f,.01f}});
    }

    // Follow the profile in the palette, not the actor's facing flag.
    // The head can turn independently. A visible brow, cheek and hairline
    // are required, including the lighter set used during a muzzle flash.
    Head profile() const {
        for (int y = 3; y < h-3; ++y) for (int x = 0; x < w; ++x) {
            for (const int d : {-1,1}) {
                auto at = [&](int dx, int dy) { return ink(x-d*dx,y+dy); };
                if (!((at(0,0) == 4 && at(1,0) == 7 && silver(at(2,0))) ||
                      (at(0,0) == 12 && at(1,0) == 3 && at(2,0) == 2))) continue;
                if (!flesh(at(2,-1)) || !flesh(at(2,1)) || !flesh(at(1,1)) ||
                    !flesh(at(2,2)) || !flesh(at(1,2))) continue;
                if (!at(3,-3) || !at(4,-1) || !at(5,-1) || !at(4,1) || !at(2,3)) continue;
                return {x,y,d};
            }
        }
        return {};
    }

    void portrait(Head head) {
        const float d = float(head.facing);
        auto p = [&](float x, float y, float z) { return point(head.x+.5f+d*x,head.y+.5f+y,z); };
        // Neck into the tank top, temple, cheekbone and angular lower jaw.
        loft(p(-2.3f,1.3f,19),p(-2.9f,5.4f,19),tan,
             {{0,.1f,.1f},{.22f,1.5f,1.5f},{.8f,1.8f,1.35f},{1,.15f,.1f}});
        loft(p(-2.25f,-2.9f,19.6f),p(-1.05f,3.45f,20.2f),skin,
             {{0,.1f,.12f},{.21f,2.2f,1.9f},{.36f,2.15f,2.04f},{.49f,1.92f,1.93f,0,.88f},
              {.62f,1.86f,2.12f},{.80f,1.62f,1.9f,-.08f*d,.85f},{.95f,.92f,1.3f,.12f*d,.88f},{1,.15f,.3f}});
        stroke(p(-3.75f,-.25f,21.65f),p(-3.36f,1.29f,21.77f),.48f,.33f,tan);
        stroke(p(-3.52f,-.07f,22),p(-3.32f,.74f,22.1f),.18f,.1f,skin);
        // The shadow across the eyes remains legible at playfield scale.
        stroke(p(-2.92f,-.38f,21.88f),p(-.47f,-.02f,21.98f),.24f,.24f,shadow,.08f*d);
        stroke(p(-2.25f,.10f,21.92f),p(-.65f,.21f,22.04f),.19f,.19f,shadow);
        stroke(p(-1.5f,.06f,22.17f),p(-1.13f,.13f,22.22f),.12f,.10f,edge);
        loft(p(-.66f,-.18f,21.32f),p(.56f,.95f,21.1f),skin,
             {{0,.14f,.16f},{.70f,.33f,.46f},{.93f,.37f,.35f,0,.87f},{1,.03f,.1f,0,.64f}});
        stroke(p(-1.87f,1.93f,22.05f),p(.08f,1.87f,21.43f),.10f,.13f,leather);
        stroke(p(-1.47f,2.18f,21.98f),p(-.21f,2.09f,21.62f),.10f,.08f,tan);

        // Sweep locks back to their observed ends. During a sprint the tips
        // follow the horizontal stream of hair rather than the shoulder.
        int tail = 5, drop = 3;
        for (int j = 4; j >= 0; --j) for (int i = 5; i <= 14; ++i) {
            if (ink(head.x-i*head.facing,head.y+j) == 7 && i > tail) {
                tail = i; drop = j;
            }
        }
        loft(p(-3,-3.52f,19.7f),p(-4.35f,2.1f,20.15f),shadow,
             {{0,.65f,.8f},{.12f,2.48f,1.82f},{.28f,2.76f,2.20f},{.52f,1.89f,2.24f},
              {.82f,1.4f,1.85f},{1,.62f,.62f}});
        for (int i = 0; i < 5; ++i) {
            const float k = float(i);
            const auto from = p(-1.f-k*.55f,-2.76f+k*.05f,21.28f+.10f*k);
            const auto to = p(-float(tail)+.68f*k,float(drop)+.48f*k,19.84f+.36f*k);
            stroke(from,to,.63f,.25f,i%2 ? shadow : lock,(-1.16f+k*.17f)*d);
            stroke(from+Vec3{0,0,.38f},to+Vec3{0,0,.17f},.09f,.04f,
                   paint(0x463745,.38f),(-1.30f+k*.17f)*d);
        }
        stroke(p(-3.36f,-2.93f,21.73f),p(.17f,-.87f,21.08f),.5f,.13f,lock,.52f*d);
        stroke(p(-3.9f,-2.31f,21.86f),p(-2.85f,.4f,22.29f),.35f,.08f,shadow,.29f*d);
    }

    // A steel strip which terminates in free space and passes over a grip.
    // Search in either direction and fit the rise from the live strip.
    Barrel barrel() const {
        Barrel best{};
        if (std::count_if(grid.begin(),grid.end(),[](const Node& n){return denim(n.ink);}) < 8) return best;
        int high = 0;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            if (!silver(ink(x,y)) || ink(x,y-1) || !silver(ink(x,y+1)) || ink(x,y+2)) continue;
            for (const int d : {-1,1}) {
                if (ink(x+d,y) || ink(x+d,y+1) || ink(x+2*d,y) || !silver(ink(x-d,y))) continue;
                for (int rise = -8; rise <= 8; ++rise) {
                    const float slope = float(rise)/16;
                    int score = 0, length = 0, grip = 0;
                    for (int j = 0; j < 18; ++j) {
                        const int u = x-d*j, v = y+int(std::round(slope*j));
                        const int points = int(silver(ink(u,v)))+int(silver(ink(u,v+1)));
                        if (!points && !silver(ink(u,v-1))) break;
                        ++length;
                        score += 3*points + int(!ink(u,v-1));
                        if (j >= 3 && j < 11 && (flesh(ink(u,v+2)) || flesh(ink(u,v+3)))) ++grip;
                    }
                    score -= std::abs(rise);
                    if (score > high && length >= 13 && grip >= 2) {
                        high = score;
                        best = {x,y,d,slope};
                    }
                }
            }
        }
        return best;
    }

    void fit(Barrel& gun) {
        // The free section may be much steeper than the shoulder end.
        // Fit the top edge of the tube independently of the shirt below.
        float xy = 0, xx = 0;
        for (int t = 1; t <= 10; ++t) {
            const int x = gun.x-t*gun.direction;
            const int y = gun.y+int(std::round(t*gun.slope));
            int edgeY = y;
            if (silver(ink(x,y-1))) --edgeY;
            else if (!silver(ink(x,y)) && silver(ink(x,y+1))) ++edgeY;
            if (!silver(ink(x,edgeY)) || ink(x,edgeY-1)) continue;
            xy += float(t*(edgeY-gun.y));
            xx += float(t*t);
        }
        if (xx >= 100 && std::abs(xy/xx-gun.slope) <= .14f)
            gun.slope = .38f*gun.slope + .62f*(xy/xx);
        // Only the steel of the confirmed free end is replaced completely
        // by the lathed tube. Keep the underlying hands and shoulder.
        for (int t = 0; t < 9; ++t) {
            const int x = gun.x-t*gun.direction;
            const int y = gun.y+int(std::round(t*gun.slope));
            for (int j = y-1; j <= y+2; ++j) {
                if (silver(ink(x,j))) node(x,j) = {};
            }
        }
    }

    void firearm(Barrel gun) {
        // Distances along the barrel run in from its tip. Keep the tip
        // registered to the animation's muzzle flash through recoil.
        auto p = [&](float t, float down, float z) {
            return point(gun.x+.5f-gun.direction*t,gun.y+.75f+gun.slope*t+down,z);
        };
        loft(p(-.47f,0,21.85f),p(17.35f,0,21.85f),steel,
             {{0,.01f,.01f},{.008f,.69f,.69f},{.048f,.69f,.69f},{.055f,.56f,.56f},
              {.89f,.56f,.56f},{.98f,.48f,.48f},{1,.01f,.01f}});
        stroke(p(.28f,-.18f,22.38f),p(8.4f,-.18f,22.38f),.086f,.062f,gunmetal);
        stroke(p(1.5f,1,21.85f),p(11.8f,1,21.85f),.49f,.5f,gunmetal);
        loft(p(8.4f,.58f,21.98f),p(18.27f,.58f,21.98f),gunmetal,
             {{0,.1f,.06f},{.04f,1.04f,.79f},{.35f,1.19f,.87f},
              {.84f,1.21f,.86f},{.97f,.79f,.65f},{1,.08f,.1f}});
        stroke(p(8.7f,.16f,22.79f),p(17.7f,.16f,22.79f),.15f,.17f,steel);
        stroke(p(9.6f,.46f,22.85f),p(12.05f,.46f,22.85f),.24f,.23f,shadow);
        stroke(p(11.65f,.55f,22.99f),p(11.91f,.55f,22.99f),.13f,.13f,edge);
        stroke(p(12.3f,1.06f,21.87f),p(14.01f,4.25f,21.83f),.8f,.72f,leather);
        // Near and far hands are independent. Only draw fingers over a
        // grip when the warm skin ramp is present below this part of it.
        for (int hand = 0; hand < 2; ++hand) {
            int total = 0, count = 0;
            for (int i = 2+hand*8; i < 10+hand*8; ++i) {
                const int x = gun.x-gun.direction*i, y = gun.y+int(std::round(i*gun.slope));
                if (flesh(ink(x,y+2)) || flesh(ink(x,y+3))) { total += i; ++count; }
            }
            if (count < 2) continue;
            const float t = float(total)/count;
            if (!hand) {
                loft(p(t+4.1f,2.6f,19.67f),p(t,2.2f,21.55f),tan,
                    {{0,.3f,.5f},{.22f,1.46f,1.25f},{.66f,1.16f,1.05f},{.93f,.87f,.86f},{1,.1f,.11f}});
            }
            stroke(p(t+1.42f,2.72f,22.1f),p(t-1.4f,1.8f,22.34f),1.08f,1.f,tan);
            for (int i = 0; i < 4; ++i) {
                const float k = t-.92f+.61f*i;
                stroke(p(k+.22f,2.78f,22.76f),p(k,1.11f+.12f*i,23.03f),.32f,.26f,skin,.09f);
            }
            stroke(p(t+1.16f,2.98f,23.06f),p(t-.46f,2.28f,23.28f),.4f,.26f,skin);
        }
    }

    // Measure the nearest connected interval on a scanline. Intervals
    // let two flexing limbs move past each other without fixed rig poses.
    struct Span {
        int l = 0, r = 0;
        int width() const { return r-l; }
        float center() const { return .5f*(l+r); }
    };
    template<typename Filter>
    Span band(int y, float x, Filter match, float tolerance = 2.f) const {
        Span best;
        for (int i = 0; i < w;) {
            if (!match(ink(i,y))) { ++i; continue; }
            const int first = i;
            while (i < w && match(ink(i,y))) ++i;
            const float dist = std::max({0.f,first-x,x-i});
            if (dist <= tolerance) {
                tolerance = dist;
                best = {first,i};
            }
        }
        return best;
    }

    void vest(Head head, Barrel gun) {
        const float d = float(head.facing);
        const int y = head.y+8;
        const auto chest = band(y,head.x-1.5f*d,silver,1);
        if (chest.width() < 3 || chest.width() > 6) return;
        const float x = chest.center();
        const int bottom = std::min(gun.y+2,y+5);
        if (bottom-y < 3) return;
        constexpr auto cloth = paint(0xa6a6aa,.86f);
        constexpr auto binding = paint(0xd0caca,.82f);
        const auto shoulder = point(x-1.33f*d,y-3.19f,19.f);
        const auto lower = point(x+.17f*d,float(bottom),19.14f);
        const float r = std::min(2.9f,chest.width()*.52f);
        loft(shoulder,lower,cloth,
             {{0,.53f,.46f},{.21f,1.81f,1.62f},{.45f,r,2.04f},
              {.58f,r,2.13f,.14f*d},{.69f,r*.98f,1.83f,.19f*d,.73f},
              {.76f,r*.97f,1.92f,.08f*d,.86f},{.95f,r*.86f,1.86f},{1,.3f,.55f}});
        stroke(point(x-2.4f*d,y-3.45f,20.62f),point(x-.76f*d,y+.53f,21.17f),
               .44f,.23f,binding,-.11f*d);
        stroke(point(x-.23f*d,y-2.85f,20.84f),point(x+1.89f*d,y-.51f,21.05f),
               .20f,.17f,cloth,-.38f*d);
    }

    void reach() {
        // A hanging arm can hide the whole face. Trace a continuous
        // skin column down from the raised fingers to the shoulder.
        const auto fingers = band(0,w*.5f,flesh,float(w));
        if (!fingers.width() || fingers.width() > 3) return;
        float x = fingers.center(), elbow = 0, shoulder = 0;
        for (int y = 1; y <= 14; ++y) {
            const auto row = band(y,x,flesh,.6f);
            if (!row.width() || row.width() > 6 || std::abs(row.center()-x) > 1.8f) return;
            x = row.center();
            if (y == 7) elbow = x;
            if (y == 13) shoulder = x;
        }
        const Vec3 hand = point(fingers.center(),.08f,19.63f);
        const Vec3 joint = point(elbow,7.51f,20.30f);
        loft(hand,joint+Vec3{0,1,0},skin,
             {{0,.43f,.25f},{.12f,1.07f,.94f},{.34f,.98f,.89f},{.71f,1.65f,1.43f},
              {.94f,1.36f,1.27f},{1,.38f,.61f}});
        loft(joint-Vec3{0,1,0},point(shoulder,16.42f,19.8f),skin,
             {{0,.46f,.31f},{.17f,1.49f,1.4f},{.39f,1.82f,1.81f},
              {.62f,1.71f,1.67f,0,.91f},{.83f,1.9f,1.92f},{1,.37f,.51f}});
        for (int i = -1; i <= 1; ++i)
            stroke(hand+Vec3{.52f*i,.04f,.59f},hand+Vec3{.55f*i,1.71f,.92f},.25f,.2f,skin);
    }

    void highlights() {
        // A specular streak in the firing animation crosses several
        // separate materials. Preserve the bright response without
        // interpreting the streak as a cuff, a slit or a break in a limb.
        for (int y = 0; y < h; ++y) for (int x = 1; x < w-1;) {
            if (ink(x,y) != 1) { ++x; continue; }
            const int first = x;
            while (ink(x,y) == 1) ++x;
            const int a = ink(first-1,y), b = ink(x,y);
            if (x-first > 2 || !((denim(a) && denim(b)) || (flesh(a) && flesh(b)))) continue;
            for (int i = first; i < x; ++i) {
                auto& n = node(i,y);
                n.ink = a;
                n.group = node(first-1,y).group;
                n.surface.color = mix(node(first-1,y).surface.color,n.surface.color,.42f);
            }
        }
    }

    void arm(Head head, Barrel gun) {
        const float d = float(head.facing);
        const int sy = head.y+7;
        const auto shoulder = band(sy,head.x+.5f-5*d,flesh,3);
        if (shoulder.width() < 3 || shoulder.width() > 6) return;
        const float upper = shoulder.center();
        float joint = upper;
        int ey = sy;
        for (int y = sy+1; y <= sy+6; ++y) {
            auto tissue = band(y,joint,flesh,1);
            // The bright firing pose adds a white highlight in the arm.
            if (tissue.width() < 2 && !gun.direction) break;
            if (!tissue.width()) break;
            const float x = d > 0 ? std::min(tissue.center(),tissue.l+2.1f)
                                  : std::max(tissue.center(),tissue.r-2.1f);
            if (std::abs(x-joint) > 2.3f) break;
            joint = x;
            ey = y;
        }
        if (ey-sy < 4) return;
        const auto start = point(upper,sy-1.85f,20.24f);
        const auto elbow = point(joint,ey+.65f,21.02f);
        loft(start,elbow+Vec3{0,1.31f,0},skin,
             {{0,.1f,.16f},{.07f,1.05f,1.03f},{.22f,1.96f,1.72f},{.35f,2.10f,1.81f},
              {.49f,1.83f,1.63f,-.08f*d,.91f},{.63f,1.96f,1.78f,.06f*d},
              {.83f,1.62f,1.32f,0,.87f},{.93f,1.34f,1.18f},{1,.13f,.12f}});
        const auto deltoid = mix(start,elbow,.26f);
        loft(deltoid+Vec3{-.22f*d,-1.54f,.37f},deltoid+Vec3{.21f*d,1.94f,1.17f},skin,
             {{0,.17f,.24f},{.23f,1.21f,.87f},{.46f,1.44f,1.20f},
              {.69f,1.37f,1.06f},{.94f,.63f,.67f,0,.87f},{1,.13f,.16f}});
        loft(mix(start,elbow,.42f)+Vec3{.48f*d,0,1.17f},elbow+Vec3{.26f*d,0,1.05f},skin,
             {{0,.19f,.43f},{.27f,1.03f,.86f},{.47f,1.25f,.97f,.14f*d},
              {.83f,.78f,.72f,0,.86f},{1,.12f,.2f}});
        // Find the forearm's distal end in the skin ramp. Lowered hands,
        // a running fist and the trigger grip have very different angles.
        float wx = joint;
        int wy = ey;
        if (gun.direction == head.facing) {
            wx = gun.x+.5f-13.55f*d;
            wy = gun.y+3+int(std::round(13.55f*gun.slope));
            if (std::abs(wx-joint) > 9.1f || std::abs(wy-ey) > 6) return;
        } else {
            for (int y = ey+1; y <= ey+10; ++y) {
                const auto tissue = band(y,wx,flesh,1.45f);
                if (!tissue.width()) break;
                wx = tissue.center();
                wy = y;
            }
            if (wy-ey < 3) return;
        }
        const Vec3 end = point(wx,wy+.55f,21.64f);
        const Vec3 dir = normalize(end-elbow);
        if (dot(end-elbow,end-elbow) < 5.f) return;
        loft(elbow-dir*1.52f,end,skin,
             {{0,.05f,.12f},{.09f,1.16f,1.38f,0,.86f},{.30f,1.61f,1.73f},
              {.58f,1.27f,1.21f,.1f*d},{.74f,.99f,.91f,0,.93f},
              {.89f,1.03f,.92f},{.98f,.71f,.58f},{1,.04f,.1f}});
        if (!gun.direction) {
            const Vec3 across = normalize({dir.y,-dir.x,0});
            for (int i = -1; i <= 1; ++i) {
                const auto tip = end+across*(.52f*i);
                stroke(tip-dir*1.47f+Vec3{0,0,.84f},tip+Vec3{0,0,.55f},.28f,.15f,skin);
            }
        }
    }

    void boot(Span sole, int top, float ankle, float toe) {
        const float floor = float(h);
        const float heel = std::clamp(ankle,sole.l+1.25f,sole.r-1.25f);
        const Vec3 a = point(ankle,float(top),19.4f), b = point(heel,floor-1.12f,19.7f);
        loft(a,b,leather,{{0,1.53f,.85f},{.04f,1.84f,1.4f},{.14f,1.89f,1.56f},
                          {.19f,1.65f,1.55f,0,.68f},{.48f,1.57f,1.47f},{.7f,1.4f,1.54f},
                          {.82f,1.55f,1.58f,0,.76f},{.95f,1.64f,1.52f},{1,1.3f,.6f}});
        const float left = float(sole.l), right = float(sole.r);
        const auto foot = point(heel-toe*1.45f,floor-1.34f,19.56f);
        const auto tip = point(toe > 0 ? right : left,floor-.55f,19.56f);
        loft(foot,tip,leather,{{0,.29f,.4f},{.12f,.97f,1.3f},{.32f,1.14f,1.57f},
                               {.64f,.78f,1.52f},{.90f,.61f,1.24f},{1,.25f,.3f}});
        stroke(point(left,floor-.32f,20.4f),point(right,floor-.32f,20.4f),.30f,.30f,shadow);
        // Buckles are inferred from the steel marks on the leather.
        for (int y = top+1; y < h-1; ++y) {
            auto mid = mix(a,b,(float(y-top)+.5f)/(h-top));
            const float x = mid.x-box.l;
            auto buckle = band(y,x,[](int i){return i == 1 || i == 2;},1.6f);
            if (buckle.width() < 1 || buckle.width() > 3) continue;
            stroke(point(x-1.7f,y+.5f,20.7f),point(x+1.7f,y+.5f,20.7f),
                   .38f,.39f,shadow,.05f);
            const float cx = std::clamp(buckle.center(),x-1.f,x+1.f);
            stroke(point(cx-.65f,y+.47f,21.35f),point(cx+.65f,y+.47f,21.35f),.29f,.28f,steel);
            stroke(point(cx-.4f,y+.32f,21.65f),point(cx+.31f,y+.32f,21.65f),.08f,.07f,edge);
        }
    }

    void leg(Span sole, int waist) {
        // Trace a planted foot up to its own ankle and knee. A crossing,
        // lifted or foreshortened leg keeps the exact adaptive shell.
        const auto opaque = [](int i){ return i != 0; };
        int top = h-1;
        float ankle = sole.center();
        for (int y = h-2; y >= h-10; --y) {
            auto bandHere = band(y,ankle,opaque,.5f);
            if (bandHere.width() < 2 || bandHere.width() > 7) return;
            if (band(y,ankle,denim,1).width()) break;
            ankle = bandHere.center();
            top = y;
        }
        if (h-top < 5 || h-top > 9 || top-waist < 7) return;
        boot(sole,top,ankle,sole.center() >= ankle ? 1.f : -1.f);
        int ky = top-4;
        auto knee = band(ky,ankle,opaque);
        if (knee.width() < 3 || knee.width() > 7 || !band(ky,ankle,denim).width()) return;
        const int hipY = waist+2;
        if (ky-hipY < 4) return;
        float hip = knee.center(), radius = .5f*knee.width();
        for (int y = ky-1; y >= hipY; --y) {
            const auto row = band(y,hip,opaque);
            if (row.width() < 3 || !band(y,hip,denim,1).width()) return;
            const float r = std::min(2.84f,row.width()*.5f);
            hip = std::clamp(hip,row.l+r,row.r-r);
            radius = r;
        }
        const Vec3 a = point(hip,hipY-1.45f,19.18f);
        const Vec3 k = point(knee.center(),ky+.5f,19.43f);
        const Vec3 b = point(ankle,top+.35f,19.23f);
        constexpr auto indigo = paint(0x28568d,.86f);
        // Share one knee ring at the measured top of the calf. The
        // trouser folds and side seam follow the leg through the bend.
        const Vec3 joint = mix(k-Vec3{0,1.32f,0},b,.20f);
        const float outer = ankle < hip ? -1.f : 1.f;
        const float r = std::min(2.46f,knee.width()*.47f);
        loft(a,joint,indigo,
             {{0,.7f,.45f},{.18f,radius*.91f,1.66f},{.42f,radius,2.2f},
              {.66f,r*1.09f,2.11f},{.76f,r*1.02f,1.94f,0,.88f},
              {.84f,r*1.05f,2.01f},{.91f,r*.98f,1.92f,0,.86f},{1,r,1.93f}},
             outer,b-joint);
        loft(joint,b,indigo,
             {{0,r,1.93f},{.4625f,r,2.1f},{.675f,r*.8f,1.72f,0,.79f},
              {.7875f,r*.91f,1.82f},{1,1.63f,1.63f}},outer);
        for (int y = ky-2; y <= ky+2; ++y) {
            const auto tear = band(y,knee.center(),flesh,2.2f);
            if (!tear.width() || tear.width() > 3 || !band(y,tear.center(),denim,1).width()) continue;
            const auto left = point(float(tear.l),y+.43f,21.51f);
            const auto right = point(float(tear.r),y+.7f,21.51f);
            // Recess the raw fabric edge behind the exposed knee.
            stroke(left+Vec3{-.18f,-.4f,-.21f},right+Vec3{.25f,-.48f,-.21f},
                   .15f,.12f,indigo);
            stroke(left,right,.55f,.46f,tan);
            break;
        }
    }

    void wardrobe() {
        int waist = 0;
        Span belt;
        for (int y = 1; y < h-7; ++y) {
            int count = 0, sum = 0;
            for (int x = 0; x < w; ++x) {
                if (denim(ink(x,y))) { ++count; sum += x; }
            }
            if (count < 4) continue;
            waist = y;
            belt = band(y-1,.5f+float(sum)/count,[](int i){return i == 7 || silver(i);},.5f);
            break;
        }
        if (!waist) return;
        if (belt.width() >= 4 && belt.width() <= 10) {
            const auto left = point(float(belt.l),waist-.61f,20.75f);
            const auto right = point(float(belt.r),waist-.46f,20.75f);
            stroke(left,right,.61f,.56f,leather,.16f);
            const auto clasp = band(waist-1,belt.center(),silver,1.3f);
            if (clasp.width()) {
                const Vec3 center = point(clasp.center(),waist-.57f,21.24f);
                stroke(center-Vec3{1,0,0},center+Vec3{1,0,0},.52f,.52f,steel);
                stroke(center-Vec3{.63f,0,0},center+Vec3{.63f,0,0},.19f,.19f,gunmetal);
            }
        }
        for (int x = 0; x < w;) {
            if (ink(x,h-1) != 7 && !silver(ink(x,h-1))) { ++x; continue; }
            const int first = x;
            while (ink(x,h-1) == 7 || silver(ink(x,h-1))) ++x;
            if (x-first >= 4 && x-first <= 8) leg({first,x},waist);
        }
    }
};

} // namespace

// A replacement is safe only when the displayed parts still form the
// bank's canonical 32 by 48 frame. Partial poses use the visible samples.
static bool fit_pose(const View& view, int slot, Mesh& mesh, const PosePack& poses) {
    const auto& ds = view.scene.machine->ds;
    const int first = ds.field(0x198a,slot);
    if (ds.field(0x19b2,slot) != 3 || first > 250 || (first&1)) return false;
    const bool flip = (ds.field(0x452,first)&32) != 0;
    const int left = std::int16_t(ds.field(0x552,first+4));
    const int top = std::int16_t(ds.field(0x652,first));
    for (int i = 0; i < 3; ++i) {
        const int p = first+i*2;
        const int x = i == 2 ? left : left+16*(i^int(flip));
        const int y = i == 2 ? top+16 : top;
        if ((ds.field(0x452,p)&0xf0) != (flip ? 0xa0 : 0x80) ||
            ds.field(0x952,p) != (i == 2 ? 32 : 16) ||
            std::int16_t(ds.field(0x552,p)) != x || std::int16_t(ds.field(0x652,p)) != y ||
            ds.field(0x752,p) != ds.field(0x16ba,slot)+288*i ||
            ds.field(0x852,p) != Machine::kFrameSeg) return false;
    }
    return poses.append(mesh,ds.field(0x1782,slot),left-view.x,top-view.y,flip);
}

bool figures(const View& view, Mesh& mesh, std::span<std::uint8_t> replace, const PosePack* poses) {
    bool fitted = false;
    std::fill(replace.begin(),replace.end(),std::uint8_t{});
    if (!view.scene.machine || view.width <= 0 || view.height <= 0) return false;
    const auto size = std::size_t(view.width)*view.height;
    if (replace.size() < size || view.layers.size() < size || view.page.pixels.size() < size) return false;
    std::array<Actor,21> cast{};
    std::vector<Sample> samples(size);
    unpack(view,samples,cast);
    for (std::size_t i = 1; i < cast.size(); ++i) {
        const auto& box = cast[i].box;
        if (box.count < 24 || box.r-box.l > 96 || box.b-box.t > 96) continue;
        Figure figure(mesh,cast[i]);
        for (int y = box.t; y < box.b; ++y) for (int x = box.l; x < box.r; ++x) {
            const int at = y*view.width+x;
            if (samples[at].owner != i) continue;
            replace[at] = 1;
            figure.sample(x-box.l,y-box.t,samples[at].ink,view.page.pixels[at]);
        }
        if (poses && figure.hero && fit_pose(view,2*int(i-1),mesh,*poses)) {
            fitted = true;
            continue;
        }
        const auto head = figure.hero ? figure.profile() : Head{};
        if (head.facing && figure.ink(head.x,head.y) == 12) figure.highlights();
        auto gun = figure.hero ? figure.barrel() : Barrel{};
        if (gun.direction) figure.fit(gun);
        figure.shell();
        if (figure.hero) {
            figure.wardrobe();
            if (head.facing) {
                figure.portrait(head);
                if (gun.direction == head.facing) figure.vest(head,gun);
                figure.arm(head,gun);
            } else figure.reach();
            if (gun.direction) figure.firearm(gun);
        }
    }
    return fitted;
}

} // namespace bt::relief
