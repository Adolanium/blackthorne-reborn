#pragma once

#include "render/relief.h"

#include <filesystem>
#include <map>

namespace bt::relief {

// A local collection of indexed meshes in frame coordinates. Unlisted
// poses continue through the normal silhouette reconstruction.
class PosePack {
public:
    bool load(const std::filesystem::path& file);
    bool append(Mesh& mesh, unsigned frame, int left, int top, bool mirror) const;
    std::size_t size() const { return poses_.size(); }

private:
    struct Pose {
        std::vector<Vertex> vertices;
        std::vector<std::uint16_t> indices;
    };
    std::map<unsigned, Pose> poses_;
};
} // namespace bt::relief
