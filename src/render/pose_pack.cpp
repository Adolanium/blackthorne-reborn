#include "render/pose_pack.h"

#include <array>
#include <fstream>

namespace bt::relief {
namespace {
using Byte = std::uint8_t;
unsigned word(const Byte* p) {
    return p[0] | (unsigned(p[1]) << 8);
}
float component(const Byte* p) {
    return float(static_cast<std::int16_t>(word(p)));
}
Vec3 vector3(const Byte* p) {
    return {component(p), component(p+2), component(p+4)};
}
} // namespace

bool PosePack::load(const std::filesystem::path& file) {
    poses_.clear();
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    if (!stream) return false;
    const auto bytes = stream.tellg();
    if (bytes < 6 || bytes > 64*1024*1024) return false;
    stream.seekg(0);
    std::vector<Byte> data(static_cast<std::size_t>(bytes));
    if (!stream.read(reinterpret_cast<char*>(data.data()), bytes)) return false;
    const auto* p = data.data();
    const auto* end = p + data.size();
    if (p[0]!='B' || p[1]!='T' || p[2]!='F' || p[3]!='1') return false;
    const unsigned count = word(p+4);
    if (!count || count > 1024) return false;
    p += 6;
    decltype(poses_) pending;
    for (unsigned i = 0; i < count; ++i) {
        if (end-p < 8) return false;
        const unsigned frame = word(p), n = word(p+2);
        const unsigned indices = word(p+4) | (word(p+6) << 16);
        p += 8;
        if (pending.contains(frame) || n < 3 || !indices || indices%3 || indices > 300000 ||
            static_cast<std::size_t>(end-p) < 18*n + 2*indices) return false;
        auto& pose = pending[frame];
        pose.vertices.reserve(n);
        for (unsigned k = 0; k < n; ++k, p += 18) {
            const auto pos = vector3(p)/512.f;
            const auto normal = vector3(p+6)/32767.f;
            const float norm = dot(normal,normal);
            if (pos.x < -2 || pos.x > 34 || pos.y < -2 || pos.y > 50 || pos.z < 10 ||
                pos.z > 35 || norm < .95f || norm > 1.05f || p[17]) return false;
            Material surface{Vec3{float(p[12]),float(p[13]),float(p[14])}/255.f, p[15]/255.f, p[16]/255.f};
            pose.vertices.push_back({pos,normalize(normal),surface});
        }
        pose.indices.reserve(indices);
        for (unsigned k = 0; k < indices; ++k, p += 2) {
            const unsigned index = word(p);
            if (index >= n) return false;
            pose.indices.push_back(static_cast<std::uint16_t>(index));
        }
    }
    if (p != end) return false;
    poses_.swap(pending);
    return true;
}

bool PosePack::append(Mesh& mesh, unsigned frame, int left, int top, bool mirror) const {
    const auto it = poses_.find(frame);
    if (it == poses_.end()) return false;
    const auto& pose = it->second;
    const auto first = mesh.vertices.size();
    mesh.vertices.resize(first+pose.indices.size());
    auto* dst = mesh.vertices.data()+first;
    for (std::size_t i = 0; i < pose.indices.size(); ++i) {
        // Reverse the triangle winding together with the projected normal.
        const auto corner = mirror ? i+2-2*(i%3) : i;
        auto v = pose.vertices[pose.indices[corner]];
        if (mirror) {
            v.position.x = 32.f-v.position.x;
            v.normal.x = -v.normal.x;
        }
        v.position.x += float(left);
        v.position.y += float(top);
        dst[i] = v;
    }
    return true;
}

} // namespace bt::relief
