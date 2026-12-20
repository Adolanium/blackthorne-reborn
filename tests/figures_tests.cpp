#include "render/relief.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace {
using namespace bt;
using namespace bt::relief;

struct Stage {
    static constexpr int side = 64;
    std::unique_ptr<Machine> machine = std::make_unique<Machine>();
    Scene scene{machine.get(),false,machine->dac.data()};
    Image page;
    std::vector<std::uint8_t> layer, replace;
    Mesh mesh;

    Stage() {
        page.resize(side,side);
        layer.resize(side*side);
        replace.resize(side*side);
        auto& ds = machine->ds;
        ds.set_u16(ds_addr::kActorEnd,2);
        ds.set_field(field::kScriptSeg,0,1);
        ds.set_field(0x19B2,0,1);
        ds.set_field(0x19DA,0,30);
        ds.set_field(0x1152,30,0x42);
        ds.set_field(0x452,0,0x180);
        ds.set_field(0x552,0,500);
        ds.set_field(0x652,0,100);
        ds.set_field(0x852,0,Machine::kFrameSeg);
        ds.set_field(0x952,0,side);
    }
    void pixel(int x, int y, std::uint8_t ink, bool flip = false) {
        const int at = y*side+x;
        if (flip) x = side-x-1;
        const int n = ((x&3)*side+y)*(side/4)+(x>>2);
        machine->frames[(n/8)*9+1+n%8] = ink;
        page.pixels[at] = 0xff000000u | ((unsigned(ink)*0x10101u) & 0xffffffu);
        layer[at] = ink ? Sprite : Empty;
    }
    void build() {
        mesh.vertices.clear();
        const View view{scene,page,page,layer,layer,side,side,500,100,0,0,0,0xC1,0,0};
        figures(view,mesh,replace);
    }
    bool valid() const {
        const auto count = std::count(layer.begin(),layer.end(),Sprite);
        if (count < 24) return mesh.vertices.empty() && std::count(replace.begin(),replace.end(),1) == 0;
        if (mesh.vertices.empty() || mesh.vertices.size()%3) return false;
        for (int i = 0; i < side*side; ++i)
            if ((layer[i] == Sprite) != (replace[i] == 1)) return false;
        float nearZ = 0, farZ = 100;
        for (const auto& v : mesh.vertices) {
            const auto& p = v.position;
            const auto& c = v.material.color;
            if (!(p.x >= -1 && p.y >= -1 && p.x <= side+1 && p.y <= side+1 &&
                  p.z >= 10 && p.z <= 35 && std::abs(dot(v.normal,v.normal)-1) < .001f &&
                  c.x >= 0 && c.x <= 1 && c.y >= 0 && c.y <= 1 && c.z >= 0 && c.z <= 1)) return false;
            nearZ = std::max(nearZ,p.z);
            farZ = std::min(farZ,p.z);
        }
        return nearZ-farZ > 1.f;
    }
    bool muzzle(bool left, int top) const {
        // The actual muzzle should land at the free end of the source
        // strip after reflection and recoil, with a cylindrical section.
        float lo = 100, hi = 0;
        for (const auto& v : mesh.vertices) {
            const auto& p = v.position;
            const float x = left ? 40.f-p.x : p.x-8.f;
            if (x < 29.f || p.y < top+8 || p.y > top+10 || v.material.metal < .4f) continue;
            if (dot(v.normal,v.normal) < .999f) return false;
            lo = std::min(lo,p.z);
            hi = std::max(hi,p.z);
        }
        return hi-lo > 1.f;
    }
};

bool ownership() {
    Stage s;
    for (int y = 4; y < 32; ++y) for (int x = 1; x <= 8; ++x) s.pixel(x,y,10);
    // A caption, a foreground lip and an unrecognised higher-priority
    // part each cut a different section out of the visible silhouette.
    s.layer[12*64+1] = Text;
    s.layer[13*64+3] = FrontCover;
    auto& ds = s.machine->ds;
    ds.set_field(0x452,2,0x380);
    ds.set_field(0x552,2,500);
    ds.set_field(0x652,2,120);
    ds.set_field(0x852,2,Machine::kStaticSeg);
    ds.set_field(0x952,2,8);
    s.machine->statics.fill(7);
    s.build();
    if (s.replace[20*64+3] || !s.replace[20*64+8]) return false;
    ds.set_field(0x452,2,0x180); // Lower part index wins ties.
    s.build();
    if (!s.valid()) return false;
    ds.set_field(0x452,0,0x1c0);
    ds.set_field(0x452,2,0);
    s.build();
    if (!s.mesh.vertices.empty() || std::count(s.replace.begin(),s.replace.end(),1)) return false;
    ds.set_field(0x452,0,0x180);
    ds.set_field(0x1152,30,0x4c); // Inventory sprites are never figures.
    s.build();
    return s.mesh.vertices.empty() && std::count(s.replace.begin(),s.replace.end(),1) == 0;
}

bool poses(const Archive& archive) {
    Stage s;
    unsigned tested = 0;
    for (int id = 0x42; id <= 0x46; ++id) {
        s.machine->ds.set_field(0x1152,30,static_cast<std::uint16_t>(id));
        const auto bank = decode_sprite_bank(archive.resource(id),id == 0x43 ? 48 : 32,48);
        if (bank.empty()) return false;
        for (std::size_t frame = 0; frame < bank.size(); ++frame) {
            const auto& pose = bank[frame];
            for (bool mirror : {false,true}) {
                s.machine->ds.set_field(0x452,0,mirror ? 0x1a0 : 0x180);
                s.machine->frames.fill(0);
                std::fill(s.layer.begin(),s.layer.end(),Empty);
                for (int y = 0; y < pose.height; ++y) for (int x = 0; x < pose.width; ++x) {
                    const int sx = mirror ? pose.width-x-1 : x;
                    s.pixel(8+x,8+y,pose.pixels[y*pose.width+sx],mirror);
                }
                s.build();
                if (!s.valid()) {
                    std::printf("Invalid pose %d/%zu (mirror %d)\n",id,frame,int(mirror));
                    return false;
                }
                if (id == 0x42 && bank.size() == 414 && (frame == 15 || frame == 191 || frame == 194) &&
                    !s.muzzle(mirror,frame == 194 ? 16 : 18)) {
                    std::printf("Misaligned barrel %zu (mirror %d)\n",frame,int(mirror));
                    return false;
                }
                ++tested;
            }
        }
    }
    std::printf("%u poses checked\n",tested);
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (!ownership()) {
        std::puts("Part coverage or priority failed");
        return 1;
    }
    if (argc > 1 && std::filesystem::exists(argv[1]) && !poses(Archive(argv[1]))) return 1;
    return 0;
}
