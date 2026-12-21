#include "render/relief_renderer.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <SDL3/SDL.h>

#include "render/relief_shaders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace bt::relief {
namespace {
using Microsoft::WRL::ComPtr;
using Context = ID3D11DeviceContext;

void check(HRESULT result, const char* what) {
    if (FAILED(result)) throw std::runtime_error(std::string(what)+" ("+std::to_string(result)+")");
}

ComPtr<ID3DBlob> compile(const char* entry, const char* stage) {
    ComPtr<ID3DBlob> code, diagnostic;
    const HRESULT hr=D3DCompile(shaders,sizeof(shaders)-1,"relief",nullptr,nullptr,entry,stage,
                                D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&diagnostic);
    if (FAILED(hr) && diagnostic)
        throw std::runtime_error(static_cast<const char*>(diagnostic->GetBufferPointer()));
    check(hr,entry);
    return code;
}

struct Texture {
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    unsigned width=0, height=0;

    void create(ID3D11Device* d, int w, int h, DXGI_FORMAT format, bool output=false) {
        *this={};
        width=w; height=h;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w; desc.Height=h;
        desc.Format=format;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(output?D3D11_BIND_RENDER_TARGET:0);
        check(d->CreateTexture2D(&desc,nullptr,&image),"create image");
        check(d->CreateShaderResourceView(image.Get(),nullptr,&view),"sample image");
        if (output) check(d->CreateRenderTargetView(image.Get(),nullptr,&target),"target image");
    }
    void write(Context* ctx, const void* src, unsigned stride=4) {
        ctx->UpdateSubresource(image.Get(),0,nullptr,src,width*stride,0);
    }

    bool load(ID3D11Device* d, Context* ctx, const std::filesystem::path& path) {
        using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
        Surface bmp(SDL_LoadBMP(path.string().c_str()),SDL_DestroySurface);
        if (!bmp || bmp->w<64 || bmp->h<64 || bmp->w>4096 || bmp->h>4096) return false;
        Surface argb(SDL_ConvertSurface(bmp.get(),SDL_PIXELFORMAT_ARGB8888),SDL_DestroySurface);
        if (!argb) return false;
        create(d,argb->w,argb->h,DXGI_FORMAT_B8G8R8A8_UNORM);
        ctx->UpdateSubresource(image.Get(),0,nullptr,argb->pixels,argb->pitch,0);
        return true;
    }
};

struct Geometry {
    ComPtr<ID3D11Buffer> buffer;
    unsigned capacity=0;
    void upload(ID3D11Device* device, Context* ctx, const Mesh& mesh) {
        const auto n=mesh.vertices.size();
        if (!n) return;
        if (n>4000000) throw std::runtime_error("oversize mesh");
        if (n>capacity) {
            buffer.Reset();
            D3D11_BUFFER_DESC desc{};
            capacity=static_cast<unsigned>(n)+16384;
            desc.ByteWidth=capacity*UINT(sizeof(Vertex));
            desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
            desc.Usage=D3D11_USAGE_DYNAMIC;
            desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            check(device->CreateBuffer(&desc,nullptr,&buffer),"allocate vertices");
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"map vertices");
        std::memcpy(mapped.pData,mesh.vertices.data(),n*sizeof(Vertex));
        ctx->Unmap(buffer.Get(),0);
    }
    void render(Context* ctx, ID3D11PixelShader* material, size_t n) const {
        if (!n) return;
        const UINT stride=sizeof(Vertex), offset=0;
        ctx->IASetVertexBuffers(0,1,buffer.GetAddressOf(),&stride,&offset);
        ctx->PSSetShader(material,nullptr,0);
        ctx->Draw(static_cast<UINT>(n),0);
    }
};

// The actor pass covers only its bounding rectangle at the existing 4x
// display scale. Keep its origin on a whole output pixel so moving the
// rectangle between frames never changes the sample pattern.
struct ActorRect {
    float x, y, right, bottom;
    bool empty() const { return right<=x || bottom<=y; }
};

ActorRect bounds(const Mesh& mesh, float width, float height) {
    float left=width, top=height, right=0, bottom=0;
    for(const auto& v:mesh.vertices) {
        left=std::min(left,v.position.x);
        top=std::min(top,v.position.y);
        right=std::max(right,v.position.x);
        bottom=std::max(bottom,v.position.y);
    }
    if(left>=right || top>=bottom) return {};
    return {std::max(0.f,std::floor(left*4)-1),std::max(0.f,std::floor(top*4)-1),
            std::min(width*4,std::ceil(right*4)+1),std::min(height*4,std::ceil(bottom*4)+1)};
}

struct Constants {
    Uniforms scene;
    ActorRect actors;
};

struct ActorTarget {
    static constexpr DXGI_FORMAT format=DXGI_FORMAT_R16G16B16A16_FLOAT;
    Texture resolved;
    ComPtr<ID3D11Texture2D> samples;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;

    bool allocate(ID3D11Device* dev, unsigned count) {
        if(count>1) {
            UINT levels=0, support=0;
            constexpr UINT required=D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE |
                                    D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
            if(FAILED(dev->CheckFormatSupport(format,&support)) || (support&required)!=required ||
               FAILED(dev->CheckMultisampleQualityLevels(format,count,&levels)) || !levels ||
               FAILED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT,count,&levels)) || !levels)
                return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=resolved.width; desc.Height=resolved.height;
        desc.MipLevels=desc.ArraySize=1;
        desc.SampleDesc.Count=count;
        desc.Format=DXGI_FORMAT_D32_FLOAT;
        desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z, color;
        ComPtr<ID3D11DepthStencilView> dsv;
        ComPtr<ID3D11RenderTargetView> rtv;
        if(FAILED(dev->CreateTexture2D(&desc,nullptr,&z)) ||
           FAILED(dev->CreateDepthStencilView(z.Get(),nullptr,&dsv))) return false;
        if(count>1) {
            desc.Format=format;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET;
            if(FAILED(dev->CreateTexture2D(&desc,nullptr,&color)) ||
               FAILED(dev->CreateRenderTargetView(color.Get(),nullptr,&rtv))) return false;
        }
        samples=color;
        depth=dsv;
        target=count>1 ? rtv : resolved.target;
        return true;
    }

    void reserve(ID3D11Device* dev, ActorRect rect) {
        const auto w=static_cast<unsigned>(rect.right-rect.x), h=static_cast<unsigned>(rect.bottom-rect.y);
        if(w<=resolved.width && h<=resolved.height) return;
        // Grow in blocks, not once per arm motion or camera step.
        const auto width=std::max(resolved.width,(w+255u)&~255u);
        const auto height=std::max(resolved.height,(h+127u)&~127u);
        *this={};
        resolved.create(dev,width,height,format,true);
        if(!allocate(dev,4) && !allocate(dev,2) && !allocate(dev,1))
            throw std::runtime_error("actor depth target");
    }
};

// Record on a separate context. ExecuteCommandList restores SDL's blend,
// viewport, shader, buffer and texture bindings before the next SDL draw.
class D3D final : public Device {
    SDL_Renderer* renderer_;
    ComPtr<ID3D11Device> device_;
    ComPtr<Context> context_, commands_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11VertexShader> mesh_vs_, full_vs_;
    ComPtr<ID3D11PixelShader> actor_, stone_, scene_, resolve_;
    ComPtr<ID3D11Buffer> uniforms_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11SamplerState> sample_;
    ComPtr<ID3D11DepthStencilView> depth_;
    ComPtr<ID3D11RenderTargetView> output_;
    ComPtr<ID3D11Texture2D> final_, read_;
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture_{nullptr,SDL_DestroyTexture};
    Geometry static_, moving_;
    ActorTarget actors_;
    Texture page_, tiles_, hud_, tags_, base_, lit_, far_, atlas_, panel_, sill_;
    std::array<Texture,4> surface_;
    unsigned loaded_=0;

    void resize(int w, int h) {
        const int sw=(w+64)*4, sh=240*4;
        auto* dev=device_.Get();
        texture_.reset(SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_TARGET,sw,sh));
        if (!texture_) throw std::runtime_error(SDL_GetError());
        SDL_SetTextureBlendMode(texture_.get(),SDL_BLENDMODE_NONE);
        final_=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(texture_.get()),
                SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
        if (!final_) throw std::runtime_error("no display texture");
        output_.Reset(); read_.Reset(); actors_={};
        check(dev->CreateRenderTargetView(final_.Get(),nullptr,&output_),"create display view");
        page_.create(dev,w,h,DXGI_FORMAT_B8G8R8A8_UNORM);
        tiles_.create(dev,w,h,DXGI_FORMAT_B8G8R8A8_UNORM);
        tags_.create(dev,w,h,DXGI_FORMAT_R8G8B8A8_UINT);
        hud_.create(dev,w+64,240,DXGI_FORMAT_B8G8R8A8_UNORM);
        base_.create(dev,w*4,h*4,DXGI_FORMAT_R16G16B16A16_FLOAT,true);
        lit_.create(dev,sw,sh,DXGI_FORMAT_R16G16B16A16_FLOAT,true);
        D3D11_TEXTURE2D_DESC ds{};
        ds.Width=w*4; ds.Height=h*4;
        ds.MipLevels=ds.ArraySize=ds.SampleDesc.Count=1;
        ds.Format=DXGI_FORMAT_D32_FLOAT;
        ds.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z;
        check(dev->CreateTexture2D(&ds,nullptr,&z),"depth image");
        depth_.Reset();
        check(dev->CreateDepthStencilView(z.Get(),nullptr,&depth_),"depth target");
    }

    void readback(Image& out) {
        D3D11_TEXTURE2D_DESC info{};
        final_->GetDesc(&info);
        if (!read_) {
            info.Usage=D3D11_USAGE_STAGING;
            info.BindFlags=0;
            info.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            info.MiscFlags=0;
            check(device_->CreateTexture2D(&info,nullptr,&read_),"capture staging");
        }
        auto* ctx=context_.Get();
        out.width=info.Width; out.height=info.Height;
        out.pixels.resize(size_t(info.Width)*info.Height);
        ctx->CopyResource(read_.Get(),final_.Get());
        D3D11_MAPPED_SUBRESOURCE data{};
        check(ctx->Map(read_.Get(),0,D3D11_MAP_READ,0,&data),"capture map");
        for (unsigned y=0;y<info.Height;++y)
            std::memcpy(out.pixels.data()+y*info.Width,static_cast<unsigned char*>(data.pData)+y*data.RowPitch,info.Width*4);
        ctx->Unmap(read_.Get(),0);
    }

public:
    D3D(SDL_Renderer* renderer, const std::filesystem::path& packs, const Materials& mat) : renderer_(renderer) {
        device_=static_cast<ID3D11Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
                                            SDL_PROP_RENDERER_D3D11_DEVICE_POINTER,nullptr));
        auto* dev=device_.Get();
        if (!dev || dev->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0)
            throw std::runtime_error("Direct3D 11 feature level 11 required");
        dev->GetImmediateContext(&context_);
        check(dev->CreateDeferredContext(0,&commands_),"deferred context");
        auto code=compile("meshVS","vs_5_0");
        check(dev->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&mesh_vs_),"mesh shader");
        static_assert(sizeof(Vertex)==48 && sizeof(Uniforms)==608 && sizeof(Constants)==624);
        D3D11_INPUT_ELEMENT_DESC attrs[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32B32_FLOAT,0,36,D3D11_INPUT_PER_VERTEX_DATA,0}};
        check(dev->CreateInputLayout(attrs,4,code->GetBufferPointer(),code->GetBufferSize(),&layout_),"vertex layout");
        code=compile("screenVS","vs_5_0");
        check(dev->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&full_vs_),"screen shader");
        auto pixel=[&](const char* name, ComPtr<ID3D11PixelShader>& shader) {
            auto ps=compile(name,"ps_5_0");
            check(dev->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&shader),name);
        };
        pixel("stonePS",stone_); pixel("actorPS",actor_); pixel("scenePS",scene_); pixel("finishPS",resolve_);
        D3D11_BUFFER_DESC u{};
        u.ByteWidth=sizeof(Constants);
        u.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(dev->CreateBuffer(&u,nullptr,&uniforms_),"scene constants");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode=D3D11_FILL_SOLID; rs.CullMode=D3D11_CULL_NONE; rs.DepthClipEnable=TRUE;
        rs.MultisampleEnable=TRUE;
        check(dev->CreateRasterizerState(&rs,&raster_),"raster state");
        D3D11_SAMPLER_DESC samp{};
        samp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        samp.ComparisonFunc=D3D11_COMPARISON_NEVER;
        samp.MaxLOD=D3D11_FLOAT32_MAX;
        check(dev->CreateSamplerState(&samp,&sample_),"texture sampler");
        auto* ctx=context_.Get();
        loaded_+=far_.load(dev,ctx,packs/"relief"/"depth.bmp");
        loaded_+=atlas_.load(dev,ctx,packs/"relief"/"stone.bmp");
        panel_.load(dev,ctx,packs/"vista"/"panel.bmp");
        sill_.load(dev,ctx,packs/"vista"/"sill.bmp");
        constexpr int levels[]={0xc0,0xcc,0xda,0xec};
        for (unsigned i=0;i<4;++i) {
            const auto m=mat.view(levels[i]);
            if (!m.samples || !m.side) continue;
            surface_[i].create(dev,m.side,m.side,DXGI_FORMAT_R8_UNORM);
            surface_[i].write(ctx,m.samples,1);
        }
    }

    unsigned assets() const override { return loaded_; }
    SDL_Texture* draw(const Draw& frame, Image* capture) override {
        if (!SDL_FlushRenderer(renderer_)) throw std::runtime_error(SDL_GetError());
        auto* ctx=context_.Get();
        auto* cmd=commands_.Get();
        auto c=frame.constants;
        const auto& height=surface_[static_cast<unsigned>(c.region)];
        c.far_map=far_.view ? 1.f : 0.f;
        c.rock_map=atlas_.view ? 1.f : 0.f;
        if (!panel_.view || !sill_.view) c.trim=0;
        c.depth_map=float(height.width);
        if (page_.width!=unsigned(c.width)) resize(int(c.width),int(c.height));
        page_.write(ctx,frame.page.pixels.data());
        tiles_.write(ctx,frame.tiles.pixels.data());
        hud_.write(ctx,frame.hud.pixels.data());
        tags_.write(ctx,frame.tags.data());
        const auto rect=bounds(frame.actors,c.width,c.height);
        const Constants data{c,rect};
        ctx->UpdateSubresource(uniforms_.Get(),0,nullptr,&data,0,0);
        if (frame.changed || !static_.buffer) static_.upload(device_.Get(),ctx,frame.room);
        if(!rect.empty()) {
            actors_.reserve(device_.Get(),rect);
            moving_.upload(device_.Get(),ctx,frame.actors);
        }

        auto bind=[&](ID3D11RenderTargetView* target, int w, int h, ID3D11DepthStencilView* z=nullptr) {
            const D3D11_VIEWPORT port{0,0,float(w),float(h),0,1};
            cmd->RSSetViewports(1,&port);
            cmd->OMSetRenderTargets(1,&target,z);
        };
        cmd->RSSetState(raster_.Get());
        cmd->VSSetConstantBuffers(0,1,uniforms_.GetAddressOf());
        cmd->PSSetConstantBuffers(0,1,uniforms_.GetAddressOf());
        cmd->PSSetSamplers(0,1,sample_.GetAddressOf());
        ID3D11ShaderResourceView* views[]={page_.view.Get(),tiles_.view.Get(),tags_.view.Get(),hud_.view.Get(),
            far_.view.Get(),atlas_.view.Get(),height.view.Get(),panel_.view.Get(),sill_.view.Get()};
        cmd->PSSetShaderResources(0,UINT(std::size(views)),views);
        cmd->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetInputLayout(layout_.Get());
        cmd->VSSetShader(mesh_vs_.Get(),nullptr,0);
        bind(base_.target.Get(),int(base_.width),int(base_.height),depth_.Get());
        constexpr float clear[]={0,0,0,0};
        cmd->ClearRenderTargetView(base_.target.Get(),clear);
        cmd->ClearDepthStencilView(depth_.Get(),D3D11_CLEAR_DEPTH,1,0);
        static_.render(cmd,stone_.Get(),frame.room.vertices.size());

        if(!rect.empty()) {
            // Keep the same projection as the room. Only translate the
            // viewport into the smaller target, preserving all subpixels.
            const D3D11_VIEWPORT crop{-rect.x,-rect.y,float(base_.width),float(base_.height),0,1};
            cmd->RSSetViewports(1,&crop);
            cmd->OMSetRenderTargets(1,actors_.target.GetAddressOf(),actors_.depth.Get());
            cmd->ClearRenderTargetView(actors_.target.Get(),clear);
            cmd->ClearDepthStencilView(actors_.depth.Get(),D3D11_CLEAR_DEPTH,1,0);
            moving_.render(cmd,actor_.Get(),frame.actors.vertices.size());
            cmd->OMSetRenderTargets(0,nullptr,nullptr);
            if(actors_.samples)
                cmd->ResolveSubresource(actors_.resolved.image.Get(),0,actors_.samples.Get(),0,ActorTarget::format);
        }

        cmd->IASetInputLayout(nullptr);
        cmd->VSSetShader(full_vs_.Get(),nullptr,0);
        bind(lit_.target.Get(),int(lit_.width),int(lit_.height));
        cmd->PSSetShaderResources(9,1,base_.view.GetAddressOf());
        ID3D11ShaderResourceView* actorView=rect.empty() ? nullptr : actors_.resolved.view.Get();
        cmd->PSSetShaderResources(11,1,&actorView);
        cmd->PSSetShader(scene_.Get(),nullptr,0);
        cmd->Draw(3,0);
        bind(output_.Get(),int(lit_.width),int(lit_.height));
        cmd->PSSetShaderResources(10,1,lit_.view.GetAddressOf());
        cmd->PSSetShader(resolve_.Get(),nullptr,0);
        cmd->Draw(3,0);
        ComPtr<ID3D11CommandList> list;
        check(cmd->FinishCommandList(FALSE,&list),"scene commands");
        ctx->ExecuteCommandList(list.Get(),TRUE);
        if (capture) readback(*capture);
        return texture_.get();
    }
};
} // namespace

std::unique_ptr<Device> open_device(SDL_Renderer* renderer, const std::filesystem::path& packs, const Materials& materials) {
    return std::make_unique<D3D>(renderer,packs,materials);
}
} // namespace bt::relief
#else
namespace bt::relief {
std::unique_ptr<Device> open_device(SDL_Renderer*, const std::filesystem::path&, const Materials&) {
    return {};
}
} // namespace bt::relief
#endif
