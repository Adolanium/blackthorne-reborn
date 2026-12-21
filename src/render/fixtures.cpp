#include "render/relief.h"
#include <algorithm>
#include <array>

namespace bt::relief {
namespace {

// Local coordinates within the original map feature. A raised centre face
// and four bevels catch different highlights as a flash moves past.
struct Forge {
    Mesh& mesh;
    float x, y;

    void strip(float ax, float ay, float bx, float by, float width, float z, Material mat) {
        const Vec3 a{x+ax,y+ay,z}, b{x+bx,y+by,z};
        const auto d=normalize(b-a);
        const Vec3 edge{-d.y*width*.5f,d.x*width*.5f,0};
        const Vec3 inset=edge*.63f, lift{0,0,std::min(.55f,.25f*width)};
        const auto l=a+d*.27f+lift, r=b-d*.27f+lift;
        mesh.quad(l-inset,r-inset,r+inset,l+inset,mat);
        mesh.quad(a-edge,b-edge,r-inset,l-inset,mat);
        mesh.quad(l+inset,r+inset,b+edge,a+edge,mat);
        mesh.quad(a-edge,l-inset,l+inset,a+edge,mat);
        mesh.quad(r-inset,b-edge,b+edge,r+inset,mat);
    }
    void stud(float u,float v,float z,float radius,Material m) {
        constexpr int n=8;
        for (int i=0;i<n;++i) {
            const float theta=6.2831853f*i/n;
            const auto pos=[&](float a){return Vec3{x+u+std::cos(a)*radius,y+v+std::sin(a)*radius,z};};
            mesh.tri(pos(theta),pos(theta+6.2831853f/n),{x+u,y+v,z+radius*.62f},m);
        }
    }

    void ladder(int area, bool foot) {
        // Rail centres, rung pitch and the different bracing patterns are
        // measured in the original 16-pixel metatiles. Keep the open areas
        // between them transparent, including where a ladder crosses sky.
        constexpr std::array<unsigned,4> wood{0x915029,0x695031,0x875720,0x88512b};
        constexpr std::array<unsigned,4> grain{0xc78346,0x96774b,0xb67b30,0xb67e3c};
        const bool keep=area==3;
        const Material rail{rgb(wood[area]),keep?.48f:.68f,keep?.44f:.07f};
        const Material worn{rgb(grain[area]),keep?.37f:.55f,keep?.51f:.08f};
        const Material brace{rail.color*.62f,.76f,.06f};
        const Material iron{rgb(0x38272a),.49f,.54f};
        const Material head{rgb(keep ? 0xd5974c : 0xac8b59),.36f,.68f};
        if(area==0) {
            strip(1.2f,2,14.45f,15.8f,2.05f,7.18f,brace);
            strip(14.8f,2,1.45f,15.8f,2.05f,7.66f,brace);
            strip(14.5f,1.9f,1.1f,15.45f,.4f,8.15f,rail);
            if(foot) strip(0,14.75f,16,14.75f,2.5f,7.35f,brace);
        }
        for(float v : {1.f,9.f}) {
            if(area==1) {
                // The forest ladder uses paired knees under the treads.
                for(int sign : {-1,1})
                    strip(8+5.f*sign,v+5.7f,8+1.4f*sign,v+2.65f,1.64f,7.37f,brace);
                strip(4.7f,v+2.64f,11.3f,v+2.64f,1.17f,7.69f,rail);
            } else if(keep) {
                strip(5.2f,v+1.45f,10.8f,v+6.65f,.87f,7.29f,brace);
                strip(10.8f,v+1.45f,5.2f,v+6.65f,.87f,7.65f,rail);
            }
        }
        for(float u : {2.f,14.f}) {
            strip(u,0,u,16,area==1 ? 2.82f : 2.15f,8.28f,rail);
            strip(u-.54f,0,u-.54f,16,.42f,8.80f,worn);
        }
        for(float v : {1.f,9.f}) {
            strip(0,v+.23f,16,v+.23f,2.16f,8.88f,brace);
            strip(0,v,16,v,1.98f,9.23f,worn);
            strip(3.5f,v-.31f,10.f,v-.46f,.26f,9.78f,rail);
            for(float u : {2.f,14.f}) {
                stud(u,v,9.78f,.8f,iron);
                stud(u,v-.08f,10.18f,.46f,head);
            }
        }
    }

    void surround() {
        // The keep has a gilt annulus with an animated centre. Sweep a
        // stepped moulding just along the lips of the ring, leaving both
        // the inset design and the changing pixels in the aperture live.
        constexpr float turn=6.2831853f;
        const Material bronze{rgb(0x8b4d28),.44f,.66f};
        const Material gold{rgb(0xcc9246),.35f,.70f};
        const Material dark{rgb(0x572b21),.61f,.42f};
        struct Edge { float radius, depth; Material metal; };
        const Edge rim[]={{22.25f,7.11f,dark},{22.83f,7.91f,bronze},{23.4f,8.52f,gold},
                          {24.06f,8.64f,bronze},{24.58f,7.21f,dark},
                          {28.33f,7.18f,bronze},{28.96f,8.55f,gold},{29.55f,8.42f,bronze},
                          {30.04f,7.19f,dark}};
        const auto at=[&](float angle,const Edge& e) {
            return Vec3{x+32+e.radius*std::cos(angle),y+31.5f+e.radius*std::sin(angle),e.depth};
        };
        for(int i=0;i<96;++i) {
            const float a=turn*i/96, b=turn*(i+1)/96;
            for(int k=0;k<8;++k) {
                if(k==4) continue;
                mesh.quad(at(a,rim[k]),at(a,rim[k+1]),at(b,rim[k+1]),at(b,rim[k]),rim[k].metal);
            }
        }
        for(int i=0;i<16;++i) {
            const float a=turn*i/16;
            const float u=32+26.55f*std::cos(a), v=31.5f+26.55f*std::sin(a);
            stud(u,v,7.53f,1.52f,dark);
            stud(u,v,8.11f,1.23f,i%4 ? bronze : gold);
            stud(u,v,8.77f,.53f,gold);
        }
    }

    void door(bool closed) {
        const Material iron{rgb(0x56636a),.43f,.72f};
        const Material edge{rgb(0x96a592),.40f,.55f};
        const Material band{rgb(0x272731),.57f,.61f};
        const Material copper{rgb(0xb8844b),.37f,.76f};
        if (closed) {
            for (int j=0;j<4;++j) {
                const float v=10+j*11.5f;
                auto steel=iron;
                steel.color=steel.color*(1.f-.078f*j);
                strip(3,v+5,19,v+8,12.2f,7.3f,steel);
                strip(7,v,18,v+3,.9f,8.15f,band);
                strip(7,v+.8f,18,v+3.8f,.43f,8.32f,edge);
            }
            strip(10,10,10,57,1.85f,8.44f,band);
            strip(10,10,10,57,.98f,8.65f,edge);
            strip(2,3,2,56,4.2f,8.6f,iron);
            strip(5,3,5,56,3.f,9.1f,edge);
            strip(18,8,18,57,5.f,8.6f,iron);
            strip(16.6f,8,16.6f,57,1.35f,9.1f,edge);
            for (int j=1;j<7;++j) {
                stud(5,5+j*7.7f,9.86f,.7f,copper);
                stud(18,8+j*7.7f,9.4f,.7f,copper);
            }
        } else {
            // The two torn sides stay attached after the centre is gone.
            for (int side : {0,1}) {
                const float u=side ? 18.f : 2.f;
                const float dir=side ? 1.f : -1.f;
                const float start=side ? 10.f : 5.f;
                strip(u,start,u+dir*2,21,3.5f,8,iron);
                strip(u+dir*2,21,u+dir*6,26,2.35f,8.35f,edge);
                strip(u+dir*4,32,u,55,4.f,8.25f,iron);
                strip(u+dir*2,33,u-dir,55,1.15f,8.9f,edge);
                strip(u+dir*4,33,u+dir*6,29,1.6f,8.7f,edge);
                stud(u+dir*1.7f,44,9.1f,.75f,copper);
            }
        }
        strip(0,2,21,9,5.f,9.31f,iron);
        strip(0,.55f,21,7.55f,1.6f,10,edge);
        strip(2,4,18,9,.8f,10,band);
        for(int i=0;i<5;++i) stud(2+4.f*i,2.4f+1.34f*i,10.25f,.63f,copper);
    }
    void torch() {
        const Material bronze{rgb(0xb07436),.43f,.57f};
        const Material black{rgb(0x452e2e),.6f,.38f};
        strip(0,6,0,27,2.35f,7.4f,black);
        strip(-.3f,6,-.3f,26,.86f,8.1f,bronze);
        for (int j=0;j<3;++j) strip(-1.46f,12+5.f*j,1.46f,12+5.f*j,1.2f,8.56f,bronze);
        strip(-6,5,6,5,2.15f,8.6f,black);
        for(int s : {-1,1}) {
            strip(6.f*s,4,0,11,1.4f,9.1f,bronze);
            strip(3.f*s,4,0,11,.88f,9.5f,bronze);
        }
        strip(-6,4,6,4,1.02f,9.66f,bronze);
        stud(0,8,9.9f,1.45f,bronze);
    }
};

bool ladder_cell(int deck, int id) {
    // Some keep cells have climbing collision but no visible ladder.
    switch(deck) {
        case 0xb7: return id==0x127 || id==0x128;
        case 0xc9: return id==0x3a || id==0x3b;
        case 0xd7: return (id>=0x45 && id<=0x47) || id==0x128;
        case 0xe9: return id==0x37;
        default: return false;
    }
}

} // namespace

void fixtures(const View& view, Mesh& mesh) {
    const auto& m=*view.scene.machine;
    const auto deck=m.ds.u16(ds_addr::kLevelDescriptor+0x25);
    if(view.area<0 || view.area>3) return;
    const auto cell=[&](int x,int y) {
        return m.cell(static_cast<std::uint16_t>(x),static_cast<std::uint16_t>(y))&1023;
    };
    const int cols=m.ds.u16(Machine::kMapWidth), rows=m.ds.u16(Machine::kMapHeight);
    for(int y=std::max(0,(view.y>>4)-3);y<rows && 16*y<view.y+view.height;++y) {
        for(int x=std::max(0,(view.x>>4)-3);x<cols && 16*x<view.x+view.width;++x) {
            const int id=cell(x,y);
            const int code=m.cell(static_cast<std::uint16_t>(x),static_cast<std::uint16_t>(y))>>10;
            if((code==3 || code==4) && ladder_cell(deck,id)) {
                Forge{mesh,float(x*16-view.x),float(y*16-view.y)}.ladder(view.area,id==0x128);
            }
            if(view.area==3 && deck==0xe9 && id==0xe4 && x+3<cols && y+3<rows) {
                bool ring=true;
                for(int j=0;j<4;++j) for(int i=0;i<4;++i)
                    if(cell(x+i,y+j)!=0xe4+j*5+i) ring=false;
                if(ring) Forge{mesh,float(x*16-view.x),float(y*16-view.y)}.surround();
            }
            if(view.area!=0 || deck!=0xb7) continue;
            if((id==0x6e || id==0x15) && x+1<cols && y+3<rows) {
                const bool intact=id==0x6e && cell(x+1,y)==0x6f && cell(x+1,y+1)==0x75;
                const bool destroyed=id==0x15 && cell(x+1,y)==1 && cell(x+1,y+1)==2;
                if(intact || destroyed)
                    Forge{mesh,float(x*16+6-view.x),float(y*16+6-view.y)}.door(intact);
            }
            if(y+1<rows && id==0xab && cell(x,y+1)==0xb7)
                Forge{mesh,float(x*16+8-view.x),float(y*16-6-view.y)}.torch();
        }
    }
}

} // namespace bt::relief
