#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ss {

struct IconUV {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    bool tint_fallback = false;
};

/// Item/block icon atlas (512 slots of 64x64, the pack's native size) loaded from Faithful 64x / local 1.8.9 packs.
class ItemTextureAtlas {
public:
    static constexpr uint32_t kAtlasW = 2048;
    static constexpr uint32_t kAtlasH = 1024;
    static constexpr uint32_t kTile = 64;
    static constexpr uint32_t kCols = 32;
    static constexpr uint32_t kRows = 16;
    static constexpr uint32_t kMaxSlots = 512;

    std::vector<uint8_t> pixels;
    uint32_t loaded_pack_icons = 0;

    void init_fallbacks();
    void load(const std::string& pack_dir, const std::string& jar_path);
    IconUV lookup(int16_t id, int16_t damage) const;
    /// Where the compass needle (32 steps) and the clock (64 steps) are, and the pseudo damage of step 0.
    int compass_frame = 16, clock_frame = 0;
    static constexpr int16_t kDial = 0x7E00;
    /// Pseudo damage values of the three drawn bow icons, far above what a bow can take.
    static constexpr int16_t kBowPulling = 0x7F00;
    /// RenderItem's choice for a bow that has been drawn for this many ticks.
    static int16_t drawn_bow_damage(int16_t damage, float ticks) {
        return ticks >= 18.0f ? static_cast<int16_t>(kBowPulling + 2) : ticks > 13.0f ? static_cast<int16_t>(kBowPulling + 1) : ticks > 0.0f ? kBowPulling : damage;
    }
    // OF-26: Custom Item Textures (CIT) named-item lookup with case-insensitive match, falling back to lookup().
    void add_cit_rule(int16_t item_id, std::string_view name_pattern, uint32_t slot);
    uint32_t register_custom_slot(const uint8_t* rgba, uint32_t w, uint32_t h);
    IconUV lookup_named(int16_t id, int16_t damage, std::string_view display_name) const;
    size_t cit_rule_count() const { return cit_rules_.size(); }

private:
    struct CitRule {
        int16_t item_id = -1;
        std::string name_pattern;  // lowercased substring
        uint32_t slot = 0;
    };
    static uint32_t make_key(int16_t id, int16_t damage) {
        return (static_cast<uint32_t>(static_cast<uint16_t>(id)) << 16) |
               static_cast<uint32_t>(static_cast<uint16_t>(damage));
    }

    IconUV slot_uv(uint32_t slot, bool tint_fallback) const;
    void blit_rgba_tile(uint32_t slot, const uint8_t* src, uint32_t w, uint32_t h);
    uint32_t fallback_slot_for(int16_t id) const;

    uint32_t next_slot_ = 0;
    std::unordered_map<uint32_t, uint32_t> slot_map_;
    std::vector<CitRule> cit_rules_;
    uint16_t fast_slot_[512]{};
};

}  // namespace ss
