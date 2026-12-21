#include "render/pose_pack.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <algorithm>

namespace {
using namespace bt::relief;
using Buffer = std::vector<std::uint8_t>;
void word(Buffer& b, int x) {
    b.push_back(static_cast<std::uint8_t>(x));
    b.push_back(static_cast<std::uint8_t>(static_cast<unsigned>(x)>>8));
}

Buffer triangle() {
    Buffer b{'B','T','F','1',1,0,15,0,3,0,3,0,0,0};
    for (auto point : {Vec3{9,12,18},Vec3{11,13,17},Vec3{10,17,19}}) {
        word(b,int(512*point.x));
        word(b,int(512*point.y));
        word(b,int(512*point.z));
        word(b,19660); word(b,0); word(b,26214);
        b.insert(b.end(),{120,100,80,165,20,0});
    }
    word(b,0); word(b,1); word(b,2);
    return b;
}
}

int main() {
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path() /
        ("bt-poses-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".btf");
    PosePack pack;
    Mesh mesh;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::fprintf(stderr, "FAIL: %s\n",name); ++failures; }
    };
    auto load = [&](const Buffer& b) {
        std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(b.data()),b.size());
        return pack.load(file);
    };
    check(!pack.load(file), "absent collection");
    const auto valid = triangle();
    check(load(valid) && pack.size()==1, "valid pose");
    check(!pack.append(mesh,16,0,0,false) && mesh.vertices.empty(), "unknown frame");
    check(pack.append(mesh,15,1,2,false) && pack.append(mesh,15,1,2,true), "two facings");
    if (mesh.vertices.size()!=6) return 1;
    const auto& a = mesh.vertices.front();
    const auto& b = mesh.vertices.back();
    check(a.position.x==10 && b.position.x==24 && a.position.y==14 && b.position.y==14 &&
          a.position.z==18 && a.normal.x>0 && b.normal.x==-a.normal.x && b.normal.z==a.normal.z,
          "mirror relative to original frame with opposite winding");
    // Bind a synthetic three-part frame on the displayed page. An
    // unrelated pose, disabled cell or changed layout must use the shell.
    auto machine = std::make_unique<bt::Machine>();
    auto& ds = machine->ds;
    ds.set_u16(bt::ds_addr::kActorEnd,2);
    ds.set_field(bt::field::kScriptSeg,0,1);
    ds.set_field(0x19b2,0,3);
    ds.set_field(0x1152,0,0x42);
    ds.set_field(0x1782,0,15);
    for (int i = 0; i < 3; ++i) {
        ds.set_field(0x452,i*2,0x180);
        ds.set_field(0x552,i*2,i==1 ? 116 : 100);
        ds.set_field(0x652,i*2,i==2 ? 216 : 200);
        ds.set_field(0x752,i*2,288*i);
        ds.set_field(0x852,i*2,bt::Machine::kFrameSeg);
        ds.set_field(0x952,i*2,i==2 ? 32 : 16);
    }
    machine->frames.fill(10);
    bt::Scene scene{machine.get(),false,machine->dac.data()};
    bt::Image page;
    page.resize(32,48);
    std::vector<std::uint8_t> layer(32*48,Sprite), replace(32*48);
    layer[30] = Text;
    const View view{scene,page,page,layer,layer,32,48,100,200,0,0,0,0xc1,0,0};
    auto build = [&] {
        mesh.vertices.clear();
        return figures(view,mesh,replace,&pack);
    };
    check(build() && mesh.vertices.size()==3 && mesh.vertices.front().position.x==9 &&
          !replace[30] && std::count(replace.begin(),replace.end(),1)==32*48-1,
          "match displayed pose and protect text");
    for (int i = 0; i < 3; ++i) ds.set_field(0x452,i*2,0x1a0);
    ds.set_field(0x552,0,116);
    ds.set_field(0x552,2,100);
    check(build() && mesh.vertices.back().position.x==23, "mirror the whole frame once");
    ds.set_field(0x1782,0,17);
    check(!build() && mesh.vertices.size()>3, "fall back for a missing pose");
    ds.set_field(0x1782,0,15);
    ds.set_field(0x652,4,217);
    check(!build() && mesh.vertices.size()>3, "independently moved cell");
    ds.set_field(0x652,4,216);
    ds.set_field(0x452,0,0);
    check(!build() && mesh.vertices.size()>3, "partial frame");

    for (auto i : {0,4,8,19,31,68}) {
        auto bad = valid;
        bad[i] ^= 0xff;
        check(!load(bad) && !pack.size(), "reject malformed input and clear previous model");
    }
    auto bad = valid;
    bad.pop_back();
    check(!load(bad), "truncated triangle");
    bad = valid;
    bad.push_back(0);
    check(!load(bad), "trailing bytes");
    bad = valid;
    bad[bad.size()-2] = 3;
    check(!load(bad), "out-of-range vertex index");
    bad = valid;
    std::fill_n(bad.begin()+20,6,0);
    check(!load(bad), "zero normal");
    bad = valid;
    bad[4] = 2;
    bad.insert(bad.end(),valid.begin()+6,valid.end());
    check(!load(bad) && !pack.size(), "duplicate frame");
    check(load(valid) && pack.size()==1, "reload after bad data");
    fs::remove(file);
    return failures ? 1 : 0;
}
