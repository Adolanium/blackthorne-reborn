#include "render/relief.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

namespace {
using namespace bt;
using namespace bt::relief;

int failures = 0;
void check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

// Synthetic map and tile page. The actor page is entirely covered so that
// accidental use of its colour or mask changes the geometry.
struct Room {
    std::unique_ptr<Machine> machine = std::make_unique<Machine>();
    Scene scene{machine.get(),true,machine->dac.data()};
    Image page, tiles;
    std::vector<std::uint8_t> layer, terrain;
    static constexpr int table = 0x6000, columns = 25, rows = 16;

    Room(int width, int height) : layer(width*height,Sprite), terrain(width*height,Front) {
        page.resize(width,height);
        tiles.resize(width,height);
        auto& ds = machine->ds;
        ds.set_u16(Machine::kMapWidth,columns);
        ds.set_u16(Machine::kMapHeight,rows);
        ds.set_u16(Machine::kMapRowBytes,columns*2);
        ds.set_u16(Machine::kMetatileTable,table);
    }
    void fill(int code, int palette, std::uint32_t color) {
        for (std::uint16_t y = 0; y < rows; ++y)
            for (std::uint16_t x = 0; x < columns; ++x)
                machine->set_cell(x,y,static_cast<std::uint16_t>(code << 10));
        for (int i = table; i < table+8; i += 2)
            machine->set_map_u16(static_cast<std::uint16_t>(i),static_cast<std::uint16_t>(palette));
        std::fill(tiles.pixels.begin(),tiles.pixels.end(),color);
    }
    Mesh make(int area, int x = 0, int y = 0, int phase = 0) const {
        Mesh mesh;
        const View view{scene,page,tiles,layer,terrain,tiles.width,tiles.height,x,y,0,0,0,0xc1,area,phase};
        scenery(view,mesh);
        return mesh;
    }
};

bool valid(const Vertex& vertex) {
    const auto [p,n,m] = vertex;
    const auto c = m.color;
    return std::isfinite(p.x) && std::isfinite(p.y) && p.z >= -14 && p.z <= 7 &&
           n.z > 0 && std::abs(dot(n,n)-1) < .0001f &&
           c.x >= 0 && c.x <= 1 && c.y >= 0 && c.y <= 1 && c.z >= 0 && c.z <= 1;
}

// Orthographic depth before the final per-pixel terrain stencil.
float depth(const Mesh& mesh, float x, float y) {
    float z = -100.f;
    const Vec3 sample{x,y,0};
    for (size_t i = 2; i < mesh.vertices.size(); i += 3) {
        const auto a = mesh.vertices[i-2].position;
        const auto b = mesh.vertices[i-1].position;
        const auto c = mesh.vertices[i].position;
        const float ab = cross(b-a,sample-a).z, bc = cross(c-b,sample-b).z, ca = cross(a-c,sample-c).z;
        if (ab >= 0 && bc >= 0 && ca >= 0)
            z = std::max(z,(a.z*bc + b.z*ca + c.z*ab) / (ab+bc+ca));
    }
    return z;
}

void rooms() {
    Room room(Renderer::kWidth + kWideExtra*2, Renderer::kHeight);
    constexpr int palettes[] = {5,2,5,4};
    constexpr unsigned colors[] = {0xff392210,0xff242553,0xff996632,0xff384571};
    float previous = -100.f;
    for (int area = 0; area < 4; ++area) {
        room.fill(1,palettes[area],colors[area]);
        const auto mesh = room.make(area);
        const auto triangles = mesh.vertices.size()/3;
        std::printf("Dense area %d, %zu triangles\n",area,triangles);
        check(triangles > 500 && triangles < 130000, "complete widescreen room within geometry budget");
        check(std::all_of(mesh.vertices.begin(),mesh.vertices.end(),valid), "bounded room, front-facing normals");
        const float p = depth(mesh,139.15f,87.7f);
        check(p > -14 && std::abs(p-previous) > .01f, "each region has its own relief");
        previous = p;
        const auto moved = room.make(area,13,9,42);
        const float q = depth(moved,126.15f,78.7f);
        check(std::abs(p-q) < .001f, "camera and animation leave the world surface stationary");
    }
}

void details() {
    Room room(48,32);
    room.fill(1,5,0xff774433);
    for (std::uint16_t i = 0; i < 3; ++i) room.machine->set_cell(i,0,1);
    room.machine->set_cell(1,1,(1 << 10) | 1);
    const auto surface = room.make(0);
    check(depth(surface,6,16.2f) > 5, "projecting worn ledge on exposed ground");
    check(depth(surface,21,23) < -14, "no stone in adjacent cell of unrelated material");
    check(std::all_of(surface.vertices.begin(),surface.vertices.end(),valid), "clipped bevels have valid normals");
    std::fill(room.terrain.begin(),room.terrain.end(),Back);
    check(room.make(0).vertices.empty(), "empty foreground cannot form a ledge");
    std::fill(room.terrain.begin(),room.terrain.end(),FrontCover);
    room.fill(1,1,0xff3366aa);
    check(room.make(0).vertices.empty(), "water remains free of geometry");
    for (int code : {3,4}) {
        room.fill(code,5,0xffb38050);
        check(room.make(0).vertices.empty(), "climbable cells left clear for the fixture pass");
    }
    check(room.make(-1).vertices.empty() && room.make(4).vertices.empty(), "non-gameplay pages");
    room.terrain.clear();
    check(room.make(0).vertices.empty(), "incomplete tile page");
}

void materials() {
    Room room(48,32);
    auto& m = *room.machine;
    room.fill(0,5,0xff775320);
    for (int j=0; j<32; ++j)
        for (int i=0; i<48; ++i)
            room.terrain[j*48+i] = (i>=3 && i<7) ? Front : Back;
    const auto post = room.make(2);
    check(depth(post,5,7)>0 && depth(post,5,17)>0 && depth(post,8,7)<-14, "narrow post aligned to mask");
    check(std::all_of(post.vertices.begin(),post.vertices.end(),valid), "fluting normals");
    std::fill(room.terrain.begin(),room.terrain.end(),Front);
    room.fill(1,6,0xff734826);
    for (std::uint16_t x=0; x<3; ++x) m.set_cell(x,0,1);
    const auto wood = room.make(1);
    check(depth(wood,5,25)>0, "raised timber beam beneath forest platform");
    check(std::all_of(wood.vertices.begin(),wood.vertices.end(),valid), "timber normals");
    room.fill(0,1,0xff20294a);
    std::fill(room.terrain.begin(),room.terrain.end(),Back);
    m.ds.set_u16(0x1d15,3);
    m.ds.set_u16(0x1d17,2);
    m.ds.set_u16(0x1ca0,6);
    m.ds.set_u16(0x25b2,0x5000);
    const auto interior = room.make(3);
    check(!interior.vertices.empty() &&
          std::all_of(interior.vertices.begin(),interior.vertices.end(),[](const Vertex& p) {
              return valid(p) && p.position.z < -5.9f;
          }), "recessed blue keep stones only behind the foreground");
    room.fill(0,6,0xff20294a);
    check(room.make(3).vertices.empty(), "unchanged background murals");
}

}  // namespace

int main() {
    rooms();
    details();
    materials();
    return failures ? 1 : 0;
}
