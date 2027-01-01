#pragma once

#include "game/inventory.hpp"
#include "ui/face_store.hpp"
#include "ui/ui.hpp"

#include <vector>

namespace ss {

struct UiSlotRect {
    int16_t window_slot = -1;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;  // hover area
    float ix = 0.0f, iy = 0.0f, isz = 0.0f;        // icon
};

/// Where the slots of the open window are, and which part of a container texture shows it.
struct ContainerLayout {
    std::vector<UiSlotRect> slots;
    UiRect panel;
    std::string texture;      // empty = drawn without a texture
    uint32_t scale = 1;
    uint32_t tex_w = 176, tex_h = 166;
    int chest_rows = 0;       // generic_54 is cut in two
    float title_x = 8.0f, title_y = 6.0f;
    bool title_centered = false, show_title = true, show_inventory_label = true;

    int16_t hit(float mx, float my) const {
        for (const UiSlotRect& r : slots) {
            if (mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h) return r.window_slot;
        }
        return -1;
    }
};

/// Same slot positions as the vanilla screens. `vanilla` off gives the client's own flat look.
void layout_container(const InventoryState& inv, uint32_t win_w, uint32_t win_h, uint32_t gui_scale, bool vanilla, ContainerLayout& out);

struct ItemTileStyle {
    bool durability = true;
    bool count = true;
    float text_scale = 1.0f;
};
/// An item icon with stack size and durability bar. Player heads show their face.
void draw_item_icon(HudRenderer& hud, const ItemTextureAtlas& atlas, FaceStore& faces, float x, float y, float size,
                    const ItemStack& st, const ItemTileStyle& style);

/// Items on their way from one slot to another. Compares the window with what it held a frame ago, so it works for every
/// kind of move: clicks, shift-clicks, number keys and what the server does.
class ItemFlights {
public:
    struct Flight {
        int16_t to = -1;           // slot, or -1 for the mouse
        float x = 0.0f, y = 0.0f;  // where it started
        uint64_t t0 = 0;
        ItemStack item;
        bool was_empty = false;    // the target shows nothing until it lands
    };
    void update(const InventoryState& inv, const ContainerLayout& lay, float mx, float my, uint64_t now_ns);
    void clear() { seen_.clear(); flying_.clear(); }
    const std::vector<Flight>& flying() const { return flying_; }
    /// Nothing is drawn in this slot yet.
    bool hides(int16_t slot) const;
    /// 0..1, with a soft landing.
    static float progress(const Flight& f, uint64_t now_ns);

private:
    struct Seen {
        int16_t slot = 0;
        ItemStack item;
    };
    std::vector<Seen> seen_;
    ItemStack cursor_;
    std::vector<Flight> flying_;
    uint8_t window_ = 0;
    std::string texture_;
};

struct ContainerView {
    uint64_t now_ns = 0;
    ItemFlights* flights = nullptr;  // null = items jump
    float opened = 1.0f;             // 0..1 while the window opens
    bool food_info = false;
    const std::vector<int16_t>* dragged = nullptr;  // slots of a running drag-split
    bool drag_one_each = false;
    bool advanced_tooltips = false;
    bool durability = true;
    bool portrait = false;  // the own player is in the atlas
    uint32_t panel_bg = 0xEE101620u, panel_border = 0xFF88CCFFu, header = 0xFFFFFFFFu;
};
/// Draws the open window with its items. Returns the enchantment button that was clicked, or -1.
int draw_container(Ui& ui, const ItemTextureAtlas& atlas, FaceStore& faces, const InventoryState& inv, const ContainerLayout& lay,
                   const ContainerView& view);

}  // namespace ss
