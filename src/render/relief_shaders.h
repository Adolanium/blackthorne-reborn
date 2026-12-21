#pragma once

namespace bt::relief {
inline constexpr char shaders[]=R"shader(
struct Lamp { float4 source; float4 tint; };
cbuffer Scene : register(b0) {
    float2 extent; float tick; float region;
    float2 origin; float2 distant;
    float pan; float active; float2 shake;
    float fade; float3 flash;
    float lightCount; float hasFar; float hasRock; float trim;
    float2 pageSize; float dim; float detailSide;
    Lamp lights[16];
    float4 actorRect;
};
Texture2D<float4> original:register(t0);
Texture2D<float4> tiles:register(t1);
Texture2D<uint4> tags:register(t2);
Texture2D<float4> hud:register(t3);
Texture2D<float4> background:register(t4);
Texture2D<float4> atlas:register(t5);
Texture2D<float> grain:register(t6);
Texture2D<float4> panel:register(t7);
Texture2D<float4> sill:register(t8);
Texture2D<float4> relief:register(t9);
Texture2D<float4> lit:register(t10);
Texture2D<float4> actors:register(t11);
SamplerState filtered:register(s0);

struct Vertex {
    float3 pos:POSITION;
    float3 n:NORMAL;
    float3 color:COLOR;
    float3 material:TEXCOORD;
};
struct Surface {
    float4 clip:SV_Position;
    float3 pos:TEXCOORD0;
    float3 n:TEXCOORD1;
    float3 color:TEXCOORD2;
    float3 material:TEXCOORD3;
};
Surface meshVS(Vertex v) {
    Surface s;
    s.pos=v.pos;
    s.clip=float4(v.pos.xy/extent*float2(2,-2)+float2(-1,1),.65-v.pos.z*.009,1);
    s.n=v.n; s.color=v.color; s.material=v.material;
    return s;
}
float4 screenVS(uint id:SV_VertexID):SV_Position {
    return float4(id==1 ? 3:-1,id==2 ? -3:1,0,1);
}
float luminance(float3 c) {return dot(c,float3(.255,.615,.13));}
float hash(float2 p) {
    float3 a=frac(p.xyx*float3(.1031,.11369,.13787));
    a+=dot(a,a.yzx+19.19);
    return frac((a.x+a.y)*a.z);
}
float noise(float2 p) {
    float2 b=floor(p), f=frac(p);
    f=f*f*(3-2*f);
    return lerp(lerp(hash(b),hash(b+float2(1,0)),f.x),
                lerp(hash(b+float2(0,1)),hash(b+1),f.x),f.y);
}
float2 quadrant(float2 uv) {
    return (float2(fmod(region,2),floor(region*.5))+.008+.984*saturate(uv))*.5;
}
float3 mist() {
    return region==0 ? float3(.29,.29,.74) : region==1 ? float3(.21,.53,.44) :
           region==2 ? float3(.76,.48,.41) : float3(.2,.31,.71);
}
float3 sun() {
    return region==0 ? float3(1,.73,.47) : region==1 ? float3(.85,1,.72) :
           region==2 ? float3(1,.78,.48) : float3(.68,.77,1);
}
float3 wallColor(float2 xy) {
    // Use alternating reflections to join opposite ends of the scan.
    float2 uv=1-abs(frac(xy/float2(238,206)) * 2-1);
    return atlas.SampleLevel(filtered,quadrant(uv),0).rgb;
}
float heightAt(float2 p) {
    return grain.SampleLevel(filtered,frac(p/detailSide),0).r;
}
float3 localLights(float3 c,float3 n,float3 p,float shine,float spec) {
    float3 sum=0;
    [loop] for (int i=0;i<(int)lightCount;i++) {
        Lamp a=lights[i];
        float3 l=float3(a.source.xy-p.xy,11-p.z*.23);
        float d=dot(l,l);
        float f=saturate(1-d/(a.source.z*a.source.z));
        if(f<=0) continue;
        float strength=f*f*a.source.w/(1+.0018*d);
        // A torch throws reflected light onto the wall above its bracket.
        if(a.tint.w==1) {
            float above=saturate((l.y+18)*.036);
            sum+=a.tint.rgb*(c+.156)*f*(.44+above*.49)*a.source.w;
        }
        if(a.tint.w==1) strength*=.93+.07*sin(tick*.71+a.source.x);
        l*=rsqrt(d+.001);
        float3 h=normalize(l+float3(0,0,1.01));
        sum+=a.tint.rgb*strength*((c+.16)*(.22+1.45*max(0,dot(l,n)))+
             spec*pow(saturate(dot(h,n)),shine));
    }
    return sum;
}

float4 materialPS(Surface v,bool actor) {
    float3 n=normalize(v.n+float3(0,0,.0001));
    if(n.z<0) n=-n;
    float3 c=v.color;
    float rough=v.material.x,metal=v.material.y;
    float2 coord=v.pos.xy+origin;
    if(!actor) {
        // Solid front tiles own the rock. The stencil clips bevels that
        // project onto the void, the falling water or a moving door.
        uint4 tag=tags.Load(int3(v.pos.xy,0));
        bool insert=v.pos.z>7;
        bool recessed=region==3 && (tag.x==1 || tag.x==3) && v.pos.z< -5.9;
        bool beam=region==1 && v.pos.z>0 && tag.x==2;
        if(!insert && !recessed && !beam && (tag.z!=0 || (tag.x!=2 && tag.x!=4))) discard;
        if(hasRock!=0 && metal<.3 && rough>.46 && !insert) {
            float3 base=wallColor(coord+v.pos.z*float2(.21,.4));
            float tint=region==3 ? .17 : region==1 ? .32 : .45;
            float3 stain=region==0 ? float3(.84,.74,1.01) : region==1 ? float3(.76,.87,1.36) :
                         region==2 ? float3(1.08,1.12,.88) : float3(.68,.81,1.13);
            c=lerp(c,base*stain,tint);
            float slopeX=luminance(base-wallColor(coord+v.pos.z*float2(.21,.4)+float2(.52,0)));
            float slopeY=luminance(base-wallColor(coord+v.pos.z*float2(.21,.4)+float2(0,.52)));
            n=normalize(n+float3(slopeX,slopeY,0)*1.72);
            c*=.61+1.16*luminance(base);
        }
        if(detailSide>0 && !insert) {
            float2 uv=(coord+v.pos.z*.21)*4.8;
            float h=heightAt(uv);
            float2 grad=float2(h-heightAt(uv+float2(1.6,0)),h-heightAt(uv+float2(0,1.6)));
            n=normalize(n+float3(grad*1.12,0));
            c*=.73+.52*h;
        }
    }
    float3 k=normalize(float3(-.42,-.81,.39));
    float diff=saturate(.16+.84*dot(n,k));
    float3 hemi=lerp(float3(.49,.31,.32),float3(.51,.61,.79),.5-.5*n.y);
    float3 key=sun();
    float3 rim=mist()*float3(.9,1.25,1.42);
    float shine=lerp(72,7,rough);
    float spec=.46*(1-rough)+metal*.47;
    float fidelity=1;
    if(actor) {
        // A normal that turns sharply within one display pixel can only
        // support a broad highlight. Widen and attenuate that lobe while
        // leaving the brushed faces of the gun and buckles intact.
        float3 dx=ddx_coarse(n), dy=ddy_coarse(n);
        float variance=min(1,dot(dx,dx)+dot(dy,dy));
        fidelity=rcp(1+1.6*variance);
        float spread=rcp(1+.085*shine*variance);
        shine=max(5,shine*spread);
        spec*=spread;
    }
    float3 h=normalize(k+float3(0,0,1));
    float3 outc=c*(hemi+key*diff*1.15+float3(.24,.18,.14)*saturate(n.x));
    outc+=key*pow(saturate(dot(n,h)),shine)*spec*lerp(float3(1,1,1),c,metal);
    float edge=pow(saturate(1-abs(n.z)),2)*saturate(-n.y+n.x*.65+.31);
    outc+=rim*edge*(actor?.78*fidelity:.38);
    float3 fill=localLights(c,n,v.pos,shine,spec);
    if(actor) {
        // A flash can light the silhouette without losing facial detail.
        outc+=min(fill*.35,(1-saturate(outc))*.42);
        outc+=.09*c+.12*c*max(0,n.z);
        outc+=.24*fidelity*rim*pow(saturate(dot(n,normalize(float3(.8,-.5,-.21)))),3);
    } else {
        outc+=fill;
        if(v.pos.z<7 && metal<.41) {
            float cavity=saturate((v.pos.z+4.4)/9);
            float3 occlusion=lerp(float3(.41,.40,.53),float3(1.01,.94,1.04),cavity);
            float light=saturate(1.3*(-n.y-.28));
            outc*=occlusion;
            outc+=float3(.077,.061,.036)*light;
            if(region==0) {
                float mass=noise(coord*float2(.016,.023)+n.xy*.013);
                float3 shade=lerp(float3(.51,.53,.72),float3(1.25,1.13,1.13),smoothstep(.18,.82,mass));
                outc*=shade;
                outc+=float3(.023,.02,.084)*(1-cavity)+light*float3(.18,.092,.015);
                outc+=fill*.36;
            }
        }
    }
    outc+=c*v.material.z;
    return float4(outc,actor ? 1 : 64+v.pos.z);
}
float4 stonePS(Surface v):SV_Target {return materialPS(v,false);}
// Evaluate the interpolants at each covered sample, including fragments
// of a thin strand or crease whose triangle misses the pixel centre.
float4 actorPS(float4 clip:SV_Position, sample float3 pos:TEXCOORD0,
               sample float3 n:TEXCOORD1, sample float3 color:TEXCOORD2,
               sample float3 material:TEXCOORD3):SV_Target {
    Surface v={clip,pos,n,color,material};
    return materialPS(v,true);
}

float4 actorAt(float2 pixel) {
    // Resolve averages opaque actor samples and transparent black. This
    // gives premultiplied colour and coverage without a second alpha pass.
    if(any(pixel<actorRect.xy) || any(pixel>=actorRect.zw)) return 0;
    return actors.Load(int3(pixel-actorRect.xy,0));
}

// Retain the original horizon and value groups. A view into the distant
// atmosphere has a smaller motion scale than the nearest terrain.
float3 sky(float2 p,float3 base) {
    float2 st=(p-float2(active+128,112))/float2(442,304)+.5;
    st.x=lerp((p.x/extent.x-.5)*.86+.5,st.x,.42);
    st+=float2(clamp(pan,-128,128)/2380.,0)+float2(sin(distant.x*.008)*.014,sin(distant.y*.01)*.045);
    float3 tint=mist();
    float3 fog=background.SampleLevel(filtered,quadrant(st),0).rgb;
    float l=luminance(base);
    float3 originalColor=base*1.33+float3(.012,.016,.032);
    if(hasFar==0) return originalColor;
    float3 c;
    if(region==0) {
        float deep=saturate(.28+l*2.9);
        c=fog*float3(.72,.58,.84)*(.48+deep*.35)+originalColor*.19;
        c+=tint*pow(saturate(1-abs(st.x-.5)*2),3)*.067;
    }else if(region==1) {
        c=fog*(.72+.68*l)*float3(.84,.97,1.0)+originalColor*.33;
    }else if(region==2) {
        c=fog*(.65+.84*l)+originalColor*.36;
    }else {
        c=fog*.54+originalColor*.73;
    }
    // Preserve copper fixtures and bright original foreground detail.
    float priority=saturate((base.r-base.b-.056)*4+(l-.32)*3.4);
    if(region==2 && l<.38) priority=0;
    c=lerp(c,originalColor,priority);
    float column=(p.x+p.y*.37+origin.x*.34+pan*.037);
    float rays=.74*noise(float2(column*.024+tick*.00069,.9))+.26*noise(float2(column*.12,4));
    float shaft=smoothstep(.41,.9,rays)*pow(saturate(1-st.y),1.44);
    float3 light=region==1 ? float3(.81,1.,.56) : region==0 ? float3(.51,.52,1.) : mist();
    float cloud=noise((p+origin*.47)*float2(.015,.036)+float2(tick*.0021,0));
    return c+shaft*light*(region==1?.38:.21)*(.61+.6*cloud)+tint*.064*cloud;
}

float3 waterfall(float2 p,float3 base) {
    float2 w=p+origin;
    float t=tick;
    float lineX=w.x+.27*sin(w.y*.029+t*.074)+.51*noise(float2(w.x*.094,w.y*.018-t*.056));
    float b=noise(float2(lineX*.42,w.y*.024-t*.105));
    float r=noise(float2(lineX*1.78,w.y*.087-t*.41));
    float veil=noise(float2(lineX*.131,w.y*.013-t*.075));
    float strand=pow(saturate(.72*b+.51*r),6);
    float glint=pow(saturate((r-.27)*1.5),12);
    float a=saturate(.045+.48*b+.45*strand+.27*veil);
    float3 col=lerp(float3(.015,.054,.28),float3(.13,.56,1),a*a);
    col+=float3(.21,.64,1.)*(.86*strand+.3*glint)*(.46+veil);
    // Ignore blue outliers from the source spray at tile edges. Soft
    // filaments narrow the curtain at its sides, without a fixed outline.
    float left=0,right=0;
    [unroll]for(int side=1;side<=5;side++) {
        left+=tags.Load(int3(p-float2(side,0),0)).z!=2 ? .2 : 0;
        right+=tags.Load(int3(p+float2(side,0),0)).z!=2 ? .2 : 0;
    }
    float edge=max(left,right);
    col*=.88+.23*veil;
    float bottom=0,top=0;
    [unroll]for(int k=1;k<=4;k++) {
        bottom+=tags.Load(int3(p+float2(0,k*2),0)).z!=2 ? .25 : 0;
        top+=tags.Load(int3(p-float2(0,k*1.5),0)).z!=2 ? .25 : 0;
    }
    if(p.y<6) top=0;
    if(p.y>extent.y-9 || tags.Load(int3(p+float2(0,25),0)).z==2 ||
       tags.Load(int3(p+float2(0,38),0)).z==2) bottom=0;
    float froth=noise(float2(w.x*.38,w.y*.45-t*.15));
    float foam=saturate((bottom+.6*top)*(.17+1.26*froth+.34*veil));
    float foamLight=saturate(froth*1.67+.53*r-.61);
    col+=foam*float3(.49,.73,.86)*foamLight;
    col=lerp(col,col*float3(.63,.84,.92),foam);
    float3 behind=background.SampleLevel(filtered,quadrant(float2((p.x-active-128)/428.+.5,p.y/280)+float2(r*.016,b*.06)),0).rgb;
    float fadeSide=smoothstep(.12,.99,edge+.57*(.59-veil)-.24*strand);
    return lerp(col+behind*float3(.26,.15,.22),behind*float3(.55,.53,.89),fadeSide*.81);
}
float3 sparks(float2 p,float2 center,float speed,float radius) {
    float2 d=p-center;
    if(abs(d.x)>radius || abs(d.y)>radius*2) return 0;
    float t=tick*speed;
    float v=0;
    [unroll] for(int j=0;j<7;j++) {
        float seed=hash(center+j*12.378);
        float age=frac(seed+t);
        float2 q=d+float2(sin(age*5+seed*40)*age*.56,age)*radius;
        v+=saturate(1-dot(q,q)*3)*(1-age);
    }
    return float3(1,.55,.1)*v*1.8;
}

float4 interfacePixel(float2 p) {
    float3 c=hud.Load(int3(p,0)).rgb;
    float x=p.x-extent.x;
    if(trim!=0) {
        if(x>=16 && x<48 && p.y<240) {
            float2 q=float2(x-32,fmod(p.y,30)-15);
            float2 u=abs(q);
            float border=max(max(u.x-15.45,u.y-14.5),dot(u,float2(.707,.707))-19.65);
            bool selected=floor(p.y/30)+1==trim;
            if(border> -1.37 || luminance(c)<.006) {
                float3 gold=selected ? float3(.98,.67,.25) : float3(.34,.237,.14);
                c=(selected ? float3(.026,.107,.133) : float3(.036,.035,.048))*
                   (.65+.47*saturate(1-dot(q,q)*.0036));
                c+=gold*smoothstep(-1.14,-.76,border)*(1-smoothstep(-.56,-.12,border))*
                   (1.08-.019*(q.x+q.y));
                c+=gold*.37*saturate(1-abs(border+1.18)*7);
                if(border>0) c=float3(.022,.019,.024);
            }
        } else if(p.y<224 && x>=0 && (x<16 || x>=48)) {
            c=panel.SampleLevel(filtered,float2(x/64,p.y/224),0).rgb;
        } else if(p.y>=224 && (x<16 || x>=48) &&
                  !(p.x>=64 && p.x<extent.x-64 && p.y>=228 && p.y<236)) {
            float u=p.x<64 ? p.x : p.x>=extent.x-64 ? 192+p.x-extent.x+64 :
                    64+(p.x-64)*128/(extent.x-128);
            c=sill.SampleLevel(filtered,float2(u/320,(p.y-224)/16),0).rgb;
        }
    }
    return float4(c,-1);
}
float4 scenePS(float4 coord:SV_Position):SV_Target {
    float2 p=coord.xy*.25;
    if(any(p>=extent)) return interfacePixel(p);
    uint4 tag=tags.Load(int3(p,0));
    float3 nativeColor=original.Load(int3(p,0)).rgb;
    if(tag.y==6) return float4(nativeColor,-1);
    float4 mesh=relief.Load(int3(coord.xy,0));
    bool sprite=tag.y==5 && tag.w==0;
    if(sprite && p.y>=8 && p.y<16 && p.x>=active+184 && p.x<active+248) {
        // Preserve the count and spacing of the live health marks.
        float2 d=float2(frac((p.x-active)/4)-.53,(p.y-12)/8);
        float shine=saturate(1-length((d+float2(-.06,.15))*float2(4,3.4)));
        float3 ruby=nativeColor*float3(1.41,1.,1.1);
        return float4(ruby+float3(.38,.22,.16)*shine,-1);
    }
    bool cover=(tag.y==4 || tag.y==3);
    float4 actor=(sprite || cover) ? 0 : actorAt(coord.xy);
    bool opaque=actor.a>=1;
    bool rock=mesh.a>0 && mesh.a<130;
    bool water=tag.z==2;
    float3 base=tiles.SampleLevel(filtered,p/extent,0).rgb;
    float3 tile=tiles.Load(int3(p,0)).rgb;
    float3 color;
    float z;
    if(opaque) {
        color=0; z=200;
    } else if(sprite) {
        // Unmodelled effects retain the source palette and original order.
        float2 uv=p/extent;
        float3 soft=original.SampleLevel(filtered,uv,0).rgb;
        float sx=luminance(soft-original.SampleLevel(filtered,uv+float2(.86,0)/extent,0).rgb);
        float sy=luminance(soft-original.SampleLevel(filtered,uv+float2(0,.86)/extent,0).rgb);
        float3 face=normalize(float3(sx,sy,.46));
        float3 albedo=lerp(nativeColor,soft,.38);
        float3 shine=localLights(albedo,face,float3(p,8),14,.04);
        color=albedo*(1.12-.35*face.y-.21*face.x)+min(shine,(1-saturate(albedo))*.46);
        z=152;
    } else if(water) {
        color=waterfall(p,base);
        z=25;
    } else if(tag.z==4) {
        // A near support passes in front of the guard on these walkways.
        float2 u=p+origin;
        float x=frac(u.x/16);
        float h=noise(u*float2(1.83,.18));
        float metal=1-smoothstep(.12,.33,abs(frac((u.y-.6)/16.)-.935)*4);
        float bevel=exp(-abs(x-.638)*22);
        color=base*(.79+.53*h)+float3(.38,.185,.085)*bevel;
        color=lerp(color,lerp(float3(.13,.082,.071),float3(.72,.53,.31),bevel),metal);
        z=72;
    } else if(rock) {
        color=mesh.rgb;
        z=mesh.a;
    } else if(tag.z==1 && !cover) {
        color=sky(p,base);
        z=5;
    } else if(tag.z==3) {
        float2 uv=p+origin;
        float frond=noise(float2(uv.x*1.7+sin(uv.y*.36),uv.y*.36));
        float vein=smoothstep(.51,.89,frond);
        color=(.43+.8*frond)*base*float3(1.26,.89,.74)+float3(.29,.29,.06)*vein;
        z=61;
    } else {
        float3 albedo=lerp(base,tile,.26);
        float2 texel=1./extent;
        float2 uv=p*texel;
        float2 slope=float2(luminance(base-tiles.SampleLevel(filtered,uv+float2(texel.x,0),0).rgb),
                            luminance(base-tiles.SampleLevel(filtered,uv+float2(0,texel.y),0).rgb));
        float3 n=normalize(float3(slope*3.7,1));
        float3 diffuse=albedo*(1.06+.4*saturate(dot(n,float3(-.4,-.75,.4))))+.016;
        color=diffuse+localLights(albedo,n,float3(p,0),16,.08);
        float fleck=noise((p+origin)*float2(2.3,.59));
        color*=.85+.3*fleck;
        color+=sun()*.16*saturate(-n.y);
        z=50;
    }

    if(!opaque && !sprite) {
        float exposure=1;
        float occluded=0, moist=0;
        float3 bounce=0;
        [unroll] for(int i=0;i<8;i++) {
            float angle=2.399963*i;
            float2 q=p+float2(cos(angle),sin(angle))*(1.1+.74*i);
            uint4 next=tags.Load(int3(clamp(q,0,extent-1),0));
            float a=relief.Load(int3(clamp(q*4,0,extent*4-1),0)).a;
            if(q.y<=p.y && next.y!=3 && next.y!=4 && next.y!=6 && (next.y!=5 || next.w!=0)) {
                float coverage=actorAt(q*4).a;
                occluded+=coverage*(q.x<=p.x ? .245 : .125);
            }
            if(z<30 && next.z==0) exposure-=.071;
            if(rock && a>z+1.2 && a<130) exposure-=.064;
            if(next.z==2) moist+=.125;
            if(next.z==1 && rock) bounce+=mist()*.028;
        }
        if(!water && region==0 && moist>0) {
            float wet=noise((p+origin)*float2(.35,.173)+float2(0,tick*.12));
            color+=moist*float3(.057,.34,.71)*(.45+wet);
            if(wet>.7) color+=float3(.19,.41,.54)*moist;
        }
        color=(color+bounce)*exposure*(1-.79*saturate(occluded));
    }

    [loop] for(int k=0;k<(int)lightCount;k++) {
        Lamp src=lights[k];
        float2 diff=p-src.source.xy;
        float r2=dot(diff,diff);
        float a=saturate(1-r2/(src.source.z*src.source.z));
        if(a<=0) continue;
        float glow=src.source.w*a*a/(1+.023*r2);
        if(src.tint.w==1) {
            glow*=.93+.07*cos(tick*.51+diff.y*.17);
            if(!opaque && !sprite) {
                color+=sparks(p,src.source.xy,.021,20);
                if(abs(diff.x)<6 && diff.y<5 && diff.y> -14) {
                    float y=(4-diff.y)/18;
                    float wind=sin(diff.y*.48+tick*.28)*y*1.73+sin(tick*.53)*y*.93;
                    float n=noise(p*float2(.41,.18)+float2(0,tick*.21));
                    float f=saturate(1-length(float2((diff.x+wind)*(1+y)*.22,(y-.21)*1.1))+.41*n-.18);
                    color=lerp(color,float3(1.64,.40+f*.64,f*f*.35)*(.65+.55*n),smoothstep(.1,.48,f));
                }
            }
        }
        color+=src.tint.rgb*glow*.42;
        actor.rgb+=src.tint.rgb*glow*(.038*actor.a);
        if(src.tint.w==1 && !opaque && !sprite) {
            float air=saturate(1-length(diff*float2(.032,.024)));
            color+=float3(1,.35,.058)*air*air*.32;
        }
    }
    if(z<31) {
        // Fine suspended motes, registered to map position and the level clock.
        float2 world=p+origin;
        float2 drift=world+tick*float2(.053,.12);
        float2 cell=floor(drift/9);
        float seed=hash(cell);
        float2 delta=frac(drift/9)*9-1-7*float2(seed,hash(cell+83.4));
        color+=float3(.61,.84,1)*saturate(1-dot(delta,delta)*4)*
               (.28+.25*sin(tick*.04+seed*41))*step(.76,seed);
    }
    // At an outer edge, uncovered samples see the fully shaded room,
    // including water, shadows, particles and torch glow. Carry coverage
    // into the finish pass to avoid a bloom discontinuity on the edge.
    color=actor.rgb+color*(1-actor.a);
    return float4(color,sprite ? 200 : actor.a>0 ? 130+70*actor.a : z);
}
float4 finishPS(float4 coord:SV_Position):SV_Target {
    float2 p=coord.xy*.25+shake;
    if(any(p<0) || any(p>=pageSize)) return float4(0,0,0,1);
    float2 at=p/pageSize;
    float4 here=lit.Load(int3(p*4,0));
    float3 color=here.rgb;
    if(here.a>0) {
        float3 bloom=0;
        float3 fine=0;
        [unroll] for(int i=0;i<12;i++) {
            float angle=i*2.399963;
            float2 dir=float2(cos(angle),sin(angle));
            float4 shade=lit.SampleLevel(filtered,at+dir*(.9+.63*i)/pageSize,0);
            bloom+=max(0,shade.rgb-.65)*step(0,shade.a);
            if(i<4) fine+=lit.SampleLevel(filtered,at+dir*.26/pageSize,0).rgb;
        }
        float coverage=saturate((here.a-130)/70);
        color=lerp(color,fine*.25,lerp(.15,.085,coverage))+bloom*lerp(.031,.009,coverage);
        if(dim!=0) color*=1-.36*smoothstep(0,30,max(active-p.x,p.x-active-256));
        float2 v=(p/extent-.5)*float2(1,.94);
        color*=1-.53*dot(v,v);
        color+=float3(.008,.009,.018);
        // A soft shoulder preserves cool and warm specular rolloff.
        float3 hi=max(0,color-.73);
        color=min(color,.73)+hi/(1+hi*3.7);
    }
    return float4(saturate(color*fade+flash*.84),1);
}
)shader";
} // namespace bt::relief
