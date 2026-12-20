#pragma once

#include <array>
#include <vector>

#include "render/materials.h"
#include "render/renderer.h"

namespace bt {

// A presentation pass over the displayed page. The simulation never samples
// this buffer. Re-presenting a page must not advance any of the effects.
class EnhancedRenderer {
public:
    explicit EnhancedRenderer(const Renderer& renderer) : base_(renderer) {}

    Materials materials;
    bool flashes = true;

    void reset();
    void tick(const Game& game);
    void render_screen(const Game& game, Image& out, const RenderOptions& opt = {});

private:
    using Layer = Renderer::Layer;
    struct Light {
        int r = 0, g = 0, b = 0;
    };
    struct Burst {
        int x, y, age, type;
    };
    struct Emitter {
        int x = 0, y = 0, energy = 0;
        void add(int sx, int sy, int weight);
    };
    struct Sources {
        Emitter warm, cool;
    };

    void lamp(int x, int y, int radius, Light colour);
    void collect_lights(const Scene& scene, bool sprites);
    void shade(Image& out, int level);
    void dim_sides(Image& out) const;
    void draw_dust(Image& out, const Machine& m);

    const Renderer& base_;
    Image native_;
    Renderer::Layers layers_{};
    int width_ = 0;
    std::vector<Light> lights_;
    std::vector<Sources> sources_;
    std::array<int, 20> previous_{};
    std::vector<Burst> bursts_;
    int level_ = -1, room_x_ = -1, room_y_ = -1;
};

}  // namespace bt
