#pragma once

#include "core/types.hpp"
#include "physics/collision.hpp"
#include "world/chunk_world.hpp"

#include <cstdint>
#include <random>
#include <vector>

namespace ss {

/// Pieces of broken blocks that fall, bounce off the ground and roll to rest, and the dots of a thrown item's path.
/// Both are little cubes drawn in one call. Nothing is uploaded or drawn while there are none.
class DebrisRenderer {
public:
    DebrisRenderer() = default;
    ~DebrisRenderer() { destroy(); }
    DebrisRenderer(const DebrisRenderer&) = delete;
    DebrisRenderer& operator=(const DebrisRenderer&) = delete;

    /// Cuts the block at (x, y, z) into pieces. `layer` is its texture, `push` the direction they fly to.
    void shatter(int x, int y, int z, int layer, const Vec3& tint, float light, const Vec3& push);
    void clear() { pieces_.clear(); }
    void step(float dt, const ChunkWorld& world);

    /// A plain cube for this frame only.
    void dot(const Vec3& at, const Vec3& half, const Vec3& color);

    void draw(const Mat4& view_proj, const Vec3& eye, uint32_t block_array, const Vec3& sun, const Vec3& ambient, float direct_exp);
    void destroy();
    size_t count() const { return pieces_.size(); }

private:
    struct Piece {
        Vec3 pos{}, vel{};
        float rot[4] = {0, 0, 0, 1}, spin[3] = {0, 0, 0};
        float half = 0.1f, age = 0.0f, life = 4.0f, light = 1.0f;
        float u = 0.0f, v = 0.0f;
        int layer = 0;
        Vec3 tint{1, 1, 1};
        bool resting = false;
    };
    struct Instance {
        float pos[3], light;
        float half[3], layer;  // layer -1 = plain color
        float rot[4];
        float uv[2], span, pad;
        float tint[4];
    };
    static_assert(sizeof(Instance) == 80);
    static constexpr size_t kMaxPieces = 360, kMaxDots = 160, kSlots = 3;

    bool init();

    std::vector<Piece> pieces_;
    std::vector<Instance> staging_;
    std::minstd_rand rng_{20270101u};
    uint32_t prog_ = 0, vao_ = 0, vbo_ = 0, slot_ = 0;
    int32_t u_vp_ = -1, u_eye_ = -1, u_sun_ = -1, u_amb_ = -1, u_exp_ = -1;
    bool failed_ = false;
};

}  // namespace ss
