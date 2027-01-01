#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ss {

/// Pixels of a skin's outer layer that are visible, one bit each.
struct SkinAlpha {
    std::array<uint64_t, 64> row{};
    bool at(uint32_t x, uint32_t y) const { return (row[y & 63u] >> (x & 63u)) & 1u; }
};

/// A rectangle of visible outer-layer pixels that becomes one raised box.
struct SkinRelief {
    uint8_t part = 0;             // 0 head, 1 body, 2 right arm, 3 left arm, 4 right leg, 5 left leg
    uint8_t face = 0;             // front, back, +X, -X, top, bottom
    uint8_t x = 0, y = 0, w = 1, h = 1;  // inside the face
};
/// Covers every visible pixel exactly once. Limbs are never covered across the elbow or knee.
inline std::vector<SkinRelief> build_skin_relief(const SkinAlpha& alpha, bool slim) {
    const int aw = slim ? 3 : 4;
    const int dims[6][5] = {{8, 8, 8, 32, 0}, {8, 12, 4, 16, 32}, {aw, 12, 4, 40, 32}, {aw, 12, 4, 48, 48}, {4, 12, 4, 0, 32}, {4, 12, 4, 0, 48}};
    std::vector<SkinRelief> out;
    for (int part = 0; part < 6; ++part) {
        const int w = dims[part][0], h = dims[part][1], d = dims[part][2], u = dims[part][3], v = dims[part][4];
        const int faces[6][4] = {{u + d, v + d, w, h}, {u + 2 * d + w, v + d, w, h}, {u + d + w, v + d, d, h}, {u, v + d, d, h}, {u + d, v, w, d}, {u + d + w, v, w, d}};
        for (int face = 0; face < 6; ++face) {
            const int fu = faces[face][0], fv = faces[face][1], fw = faces[face][2], fh = faces[face][3];
            bool done[12][8]{};
            auto open = [&](int x, int y) { return !done[y][x] && alpha.at(static_cast<uint32_t>(fu + x), static_cast<uint32_t>(fv + y)); };
            for (int y = 0; y < fh; ++y) {
                for (int x = 0; x < fw; ++x) {
                    if (!open(x, y)) continue;
                    int rw = 1, rh = 1;
                    while (x + rw < fw && open(x + rw, y)) ++rw;
                    const int last = part >= 2 && face < 4 && y < 6 ? 6 : fh;
                    for (; y + rh < last; ++rh) {
                        bool all = true;
                        for (int k = 0; k < rw && all; ++k) all = open(x + k, y + rh);
                        if (!all) break;
                    }
                    for (int b = 0; b < rh; ++b) {
                        for (int a = 0; a < rw; ++a) done[y + b][x + a] = true;
                    }
                    out.push_back({static_cast<uint8_t>(part), static_cast<uint8_t>(face), static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(rw), static_cast<uint8_t>(rh)});
                }
            }
        }
    }
    return out;
}

}  // namespace ss
