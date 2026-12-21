#include "render/relief_renderer.h"

#include "data/level.h"
#include "render/water.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <exception>

namespace bt {
namespace {
using namespace relief;

void add_light(Uniforms& c, float x, float y, float radius, float strength, Vec3 colour, float kind) {
    if (x < -radius || x >= c.width+radius || y < -radius || y >= c.height+radius) return;
    if (c.lights >= std::size(c.sources)) return;
    c.sources[static_cast<int>(c.lights++)] = {x, y, radius, strength, colour.x, colour.y, colour.z, kind};
}

void actor_lights(Uniforms& c, const View& v, bool flashes) {
    const auto& ds = v.scene.machine->ds;
    const int end = std::min<int>(ds.u16(ds_addr::kActorEnd), 0x28);
    for (int s=0; s<end; s+=2) {
        if (!ds.field(field::kScriptSeg,s) || (ds.field(field::kFlags,s)&0x200)) continue;
        const float x = float(static_cast<std::int16_t>(ds.field(field::kX,s)) - v.x);
        const float y = float(static_cast<std::int16_t>(ds.field(field::kY,s)) - v.y);
        switch (ds.field(field::kType,s)) {
        case 0x19: add_light(c,x,y,30,.76f,{.13f,.8f,1},3); break;
        case 4: if (flashes) add_light(c,x,y,94,3.2f,{1,.34f,.07f},2); break;
        case 5: if (flashes) add_light(c,x,y,61,2.85f,{1,.68f,.23f},2); break;
        case 6: if (flashes) add_light(c,x,y,29,1.5f,{1,.64f,.12f},2); break;
        }
    }
}

struct Wick { int x=0, y=0, weight=0; };

// Keep map materials separate from the transient part pool. Blue wall tiles
// in the keep must never acquire a waterfall from matching a palette colour.
void classify(Draw& d, const View& v, std::span<const std::uint8_t> replace) {
    const auto& m = *v.scene.machine;
    const int cols = (v.width+15)/16;
    std::vector<Wick> fire(cols*((v.height+15)/16));
    d.tags.resize(v.layers.size());
    const int table = m.ds.u16(Machine::kMetatileTable);
    for (int y=0; y<v.height; ++y) {
        for (int x=0; x<v.width;) {
            const int wx=x+v.x, wy=y+v.y;
            const int end=std::min(v.width,x+8-(wx&7));
            const auto cell=m.cell(static_cast<std::uint16_t>(wx>>4),static_cast<std::uint16_t>(wy>>4));
            const int off=table + (cell&0x3ff)*8 + ((wy&8)>>1) + ((wx&8)>>2);
            const TileRef ref{m.map_u16(static_cast<std::uint16_t>(off))};
            const int type=cell>>10, row=ref.palette_row();
            const bool farTile=(v.area<=1 && row==6 && (!type || (v.area==1 && type==32))) ||
                               (v.area==2 && row==3 && (!type || (type==1 && (wy&8))));
            const bool curtain=v.area==0 && water_cell(m,wx,wy);
            for (; x<end; ++x) {
                const int i=y*v.width+x;
                const auto p=d.tiles.pixels[i];
                const int r=(p>>16)&255, g=(p>>8)&255, b=p&255;
                const auto layer=v.terrain[i];
                const bool distant=layer==Back || layer==Empty ||
                        (layer==Front && farTile && (v.area!=1 || b>=r));
                const bool water=v.area==0 && ((curtain && (layer==Front || layer==FrontCover)) ||
                        (distant && b>r+14 && g>r && b>=g));
                const bool vegetation=v.area==0 && !water && (layer==Front || layer==FrontCover) &&
                        g>r+8 && g>b+7;
                const int number=cell&0x3ff;
                const bool upright=v.area==2 && layer==FrontCover &&
                    (number==0x6d || number==0x65 || number==0x5c);
                const unsigned feature=water ? 2 : vegetation ? 3 : upright ? 4 : distant ? 1 : 0;
                d.tags[i]=unsigned(layer) | (unsigned(v.layers[i])<<8) | (feature<<16) |
                          (unsigned(replace[i]!=0)<<24);
                if (r>205 && g>82 && g>b+70 && r>g+24) {
                    auto& fireCell=fire[(y/16)*cols+x/16];
                    const int energy=std::min({r-200,g-70,g-b-64});
                    fireCell.x+=x*energy; fireCell.y+=y*energy; fireCell.weight+=energy;
                }
            }
        }
    }
    for (const auto& f : fire) {
        if (f.weight<64) continue;
        const float x=float(f.x)/f.weight, y=float(f.y)/f.weight;
        bool near=false;
        for (int i=0;i<int(d.constants.lights);++i) {
            const auto& l=d.constants.sources[i];
            if (l.kind==1 && std::abs(x-l.x)<11 && std::abs(y-l.y)<17) near=true;
        }
        if (!near) add_light(d.constants,x,y,57,std::min(1.75f,.75f+float(f.weight)/650.f),{1,.41f,.088f},1);
    }
}

} // namespace

void ReliefRenderer::prepare(const Scene& scene, int level, RenderOptions opt, bool flashes) {
    using namespace relief;
    const auto& ds=scene.machine->ds;
    auto& d=frame_;
    auto& c=d.constants;
    c={};
    const int w=Renderer::kWidth+opt.extra*2, h=Renderer::kHeight;
    const int area=Materials::region(level);
    c.width=float(w); c.height=float(h);
    c.view_width=float(w+64); c.view_height=240;
    c.region=float(area); c.clock=float(ds.u16(0x31a));
    c.dim=opt.dim_sides && opt.extra ? 1.f : 0.f;
    const auto* base=ds.raw()+0x4a12;
    const int peak=*std::max_element(scene.palette,scene.palette+768);
    const bool fade=(ds.u16(0x326)&0x80)!=0;
    c.fade=std::min(1.f,peak/63.f);
    if (flashes && !fade) {
        auto delta=[&](int k){return float(std::max(0,int(scene.palette[k])-base[k]))/63;};
        c.red=delta(0); c.green=delta(1); c.blue=delta(2);
    }
    auto unlit=scene;
    unlit.palette=base;
    opt.dim_sides=false;
    base_.playfield(unlit,d.page,opt,&layers_,&d.tiles);
    d.hud.resize(w+64,240);
    base_.draw_hud(unlit,d.hud);
    const auto& m=layers_;
    const auto layer_bytes=[](const auto& layers) {
        return std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(layers.data()),layers.size());
    };
    static_assert(int(Renderer::Layer::Text)==int(relief::Text) && sizeof(Renderer::Layer)==1);
    const View view{scene,d.page,d.tiles,layer_bytes(m.pixels),layer_bytes(m.tiles),w,h,
                    m.x,m.y,m.back_x,m.back_y,m.shift,level,area,int(c.clock)};
    c.map_x=float(m.x); c.map_y=float(m.y); c.back_x=float(m.back_x); c.back_y=float(m.back_y);
    c.active=float(m.shift);
    c.trim=float(ds.u16(0x1cb0)/2+1);
    c.pan=float(int(static_cast<std::int16_t>(ds.field(field::kX,0)))-m.x-m.shift-128);
    c.shake_x=opt.shake ? float(ds.s16(0x344)) : 0;
    c.shake_y=opt.shake ? float(ds.s16(0x346)) : 0;
    replace_.assign(w*h,0);
    d.actors.vertices.clear();
    d.fitted=false;
    if (opt.sprites) {
        actor_lights(c,view,flashes);
        d.fitted=figures(view,d.actors,replace_,&poses_);
    }
    classify(d,view,replace_);
    // Map mutations such as a breach change the geometry. The actor pool,
    // water animation, and the displayed palette can advance independently.
    d.changed=level!=last_level_ || last_x_!=m.x || last_y_!=m.y || w!=last_width_;
    const int cols=w/16+3, rows=h/16+5;
    key_.resize(cols*rows);
    for (int y=0; y<rows; ++y) {
        for (int x=0; x<cols; ++x) {
            const auto cell=scene.machine->cell(static_cast<std::uint16_t>((m.x>>4)+x-1),
                                                static_cast<std::uint16_t>((m.y>>4)+y-3));
            auto& cached=key_[y*cols+x];
            if (cell!=cached) d.changed=true;
            cached=cell;
        }
    }
    if (d.changed) {
        last_x_=m.x; last_y_=m.y; last_width_=w; last_level_=level;
        d.room.vertices.clear();
        scenery(view,d.room);
        fixtures(view,d.room);
    }
}

bool ReliefRenderer::open(SDL_Renderer* sdl, const std::filesystem::path& packs, const Materials& materials) {
    close();
    last_level_=-1;
    try {
        device_=relief::open_device(sdl,packs,materials);
        if (device_) poses_.load(packs/"relief"/"player.btf");
    } catch (const std::exception& ex) {
        close();
        SDL_Log("3D presentation unavailable: %s",ex.what());
    }
    return bool(device_);
}

SDL_Texture* ReliefRenderer::render(const Game& game, const RenderOptions& opt, bool flashes, Image* capture) {
    const auto scene=game.display();
    if (!device_ || !(scene.machine->ds.u16(0x1cf6)&1) || Materials::region(game.level_id())<0) return nullptr;
    try {
        prepare(scene,game.level_id(),opt,flashes);
        return device_->draw(frame_,capture);
    } catch (const std::exception& ex) {
        SDL_Log("Restoring the software presentation: %s",ex.what());
        close();
        return nullptr;
    }
}

} // namespace bt
