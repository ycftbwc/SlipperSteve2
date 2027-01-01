#pragma once

#include "core/types.hpp"
#include "game/entities.hpp"
#include "render/fresh_moves.hpp"
#include "render/item_mesh.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ss {

/// One box of a model as the entity shader reads it.
struct EntityPartGPU {
    float pivot[3];        //  0..11: world-space pivot
    uint32_t uv_whd;       // 12..15: u:6 | v:6 | w:5 | h:5 | d:5 | layer:5 (skin space)
    float offset[3];       // 16..27: box center relative to the pivot
    uint32_t color_flags;  // 28..31: RGB8 | hurt:4 | flags:4
    float size[3];         // 32..43
    float rot[3];          // 44..55: rotation quaternion without w, which is never negative
    uint32_t extra;        // 56..59: added to layer:8 | u+64 | v+64 | texture is 128 wide | side faces repeat the edge texels
    float pad;             // 60..63
};
static_assert(sizeof(EntityPartGPU) == 64, "EntityPartGPU must be 64 bytes");

/// Layers of the entity texture array. Downloaded player skins start at LAYER_DYNAMIC.
enum EntityLayer : uint32_t {
    LAYER_STEVE, LAYER_ALEX, LAYER_PIGMAN, LAYER_STAND, LAYER_ZOMBIE, LAYER_SKELETON, LAYER_CREEPER, LAYER_FARMER,
    LAYER_DIAMOND, LAYER_IRON, LAYER_GOLD, LAYER_WHITE, LAYER_LEATHER, LAYER_LEATHER_OVERLAY, LAYER_CHAIN, LAYER_EMISSIVE,
    LAYER_COW, LAYER_PIG, LAYER_SHEEP, LAYER_FUR, LAYER_CHICKEN, LAYER_WOLF, LAYER_SPIDER, LAYER_ENDERMAN,
    LAYER_SLIME, LAYER_MAGMA, LAYER_GOLEM, LAYER_BOAT, LAYER_MINECART, LAYER_LIBRARIAN, LAYER_PRIEST, LAYER_SMITH,
    LAYER_WITHER_SKELETON,
    LAYER_HORSE,                              // one per look: seven coats, donkey, mule, zombie, skeleton
    LAYER_PAINTING = LAYER_HORSE + 11,        // four quarters of the 256x256 sheet
    LAYER_DYNAMIC = LAYER_PAINTING + 4
};
constexpr uint32_t kDynamicSkins = 48;
constexpr uint32_t kEntityLayers = LAYER_DYNAMIC + kDynamicSkins;
constexpr uint32_t kEntityTexSize = 128;

/// Loads the fixed layers from the local 1.8.9 packs (cached after the first start). Returns kEntityTexSize^2 * 32 RGBA.
std::vector<uint8_t> load_entity_textures(const std::string& pack_dir, const std::string& jar_path);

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
std::vector<SkinRelief> build_skin_relief(const SkinAlpha& alpha, bool slim);

/// Everything the model code needs to know about one entity in this frame.
struct EntityModelInput {
    const Entity* e = nullptr;
    Vec3 pos{};
    float body_yaw = 0.0f, head_yaw = 0.0f;   // radians
    float limb_swing = 0.0f, limb_speed = 0.0f;
    float swing = 0.0f, sneak = 0.0f, sprint = 0.0f;
    float age = 0.0f;                         // ticks
    float hurt = 0.0f;                        // 1..0
    float light = 1.0f;                       // local brightness 0..1
    float death = 0.0f;                       // 0..1 falling over
    uint32_t skin_layer = LAYER_STEVE;
    uint32_t cape_layer = 0;                  // 0 = no cape
    bool slim = false;
    bool fresh_moves = true;
    bool joints = false;                      // knees and elbows
    const std::vector<SkinRelief>* relief = nullptr;  // raised outer skin layer, drawn into `detail`
    std::vector<EntityPartGPU>* detail = nullptr;
    uint32_t skull_layer = LAYER_STEVE;       // worn player head
    BodyMotion motion;
    bool climbing = false;
    bool legs_only = false;                   // own body seen from first person
    int lod = 0;                              // 0 full, 1 no outer skin layer, 2 also no armor trim or cape
};

/// Appends all boxes of the entity and queues the items it holds or wears.
void push_entity_model(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal);

/// A player or mob head standing on its own, as a block or a dropped item.
void push_skull(const Vec3& pos, float yaw, float scale, float light, uint8_t type, uint32_t player_layer, std::vector<EntityPartGPU>& out);

/// View-space matrix of the item in the player's right hand for a model centered on the origin (ItemRenderer, 1.8.9).
Mat4 first_person_item_transform(int16_t item_id);

/// Total model height scale vanilla applies to players.
constexpr float kPlayerScale = 0.9375f;

}  // namespace ss
