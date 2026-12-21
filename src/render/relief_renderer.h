#pragma once

#include "render/pose_pack.h"
#include "render/materials.h"
#include <filesystem>
#include <memory>

struct SDL_Renderer;
struct SDL_Texture;

namespace bt::relief {
struct Light {
    float x, y, radius, strength;
    float r, g, b, kind;
};
struct Uniforms {
    float width, height, clock, region;
    float map_x, map_y, back_x, back_y;
    float pan, active, shake_x, shake_y;
    float fade, red, green, blue;
    float lights, far_map, rock_map, trim;
    float view_width, view_height, dim, depth_map;
    Light sources[16];
};
struct Draw {
    Uniforms constants;
    Image page, tiles, hud;
    std::vector<std::uint32_t> tags;
    Mesh room, actors;
    bool changed = true, fitted = false;
};

class Device {
public:
    virtual ~Device() = default;
    virtual SDL_Texture* draw(const Draw& frame, Image* capture) = 0;
    virtual unsigned assets() const = 0;
};
std::unique_ptr<Device> open_device(SDL_Renderer* renderer, const std::filesystem::path& packs, const Materials& materials);
}

namespace bt {
// The renderer reads a displayed page. Nothing in the game needs the
// graphics device to load a level or restore a checkpoint.
class ReliefRenderer {
public:
    explicit ReliefRenderer(const Renderer& renderer) : base_(renderer) {}
    bool open(SDL_Renderer* sdl, const std::filesystem::path& packs, const Materials& materials);
    void close() { device_.reset(); poses_ = {}; }
    unsigned assets() const { return device_ ? device_->assets() : 0; }
    std::size_t pose_count() const { return poses_.size(); }
    bool available() const { return bool(device_); }
    SDL_Texture* render(const Game& game, const RenderOptions& options, bool flashes, Image* capture);
    void prepare(const Scene& scene, int level, RenderOptions options, bool flashes);
    const relief::Draw& frame() const { return frame_; }

private:
    const Renderer& base_;
    std::unique_ptr<relief::Device> device_;
    Renderer::Layers layers_{};
    relief::Draw frame_;
    relief::PosePack poses_;
    std::vector<std::uint8_t> replace_;
    std::vector<std::uint32_t> key_;
    int last_level_ = -1, last_x_ = -1, last_y_ = -1, last_width_ = -1;
};
} // namespace bt
