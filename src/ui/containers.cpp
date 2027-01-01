#include "ui/containers.hpp"

#include <cstdio>

namespace ss {

namespace {

uint32_t argb_to_abgr(uint32_t c) { return (c & 0xFF00FF00u) | ((c & 0xFFu) << 16) | ((c >> 16) & 0xFFu); }

/// Flat layout of the client's own theme: everything in rows of nine.
void layout_flat(const InventoryState& inv, float win_w, float win_h, ContainerLayout& out) {
    constexpr float kSlot = 38.0f, kStep = 42.0f, kPad = 12.0f, kHeader = 22.0f, kGap = 10.0f;
    const bool box = inv.container_window_id != 0;
    const int cs = static_cast<int>(inv.container_slot_count);
    const int rows = box ? std::max(1, (cs + 8) / 9) : 2;
    const float pw = kPad * 2.0f + 9.0f * kStep - 4.0f;
    const float ph = kPad * 2.0f + kHeader + static_cast<float>(rows + 3) * kStep + kGap * 2.0f + kSlot;
    out.panel = {std::floor((win_w - pw) * 0.5f), std::floor((win_h - ph) * 0.5f), pw, ph};
    const float x0 = out.panel.x + kPad;
    float y = out.panel.y + kPad + kHeader;
    auto add = [&](int slot, float x, float sy) {
        out.slots.push_back({static_cast<int16_t>(slot), x, sy, kSlot, kSlot, x + 3.0f, sy + 3.0f, kSlot - 6.0f});
    };
    if (box) {
        for (int i = 0; i < cs; ++i) add(i, x0 + static_cast<float>(i % 9) * kStep, y + static_cast<float>(i / 9) * kStep);
    } else {
        for (int a = 0; a < 4; ++a) add(5 + a, x0 + static_cast<float>(a % 2) * kStep, y + static_cast<float>(a / 2) * kStep);
        for (int c = 0; c < 4; ++c) add(1 + c, x0 + static_cast<float>(5 + c % 2) * kStep, y + static_cast<float>(c / 2) * kStep);
        add(0, x0 + 8.0f * kStep, y + 0.5f * kStep);
    }
    y += static_cast<float>(rows) * kStep + kGap;
    const int first = box ? cs : 9;
    for (int i = 0; i < 27; ++i) add(first + i, x0 + static_cast<float>(i % 9) * kStep, y + static_cast<float>(i / 9) * kStep);
    y += 3.0f * kStep + kGap;
    for (int c = 0; c < 9; ++c) add(first + 27 + c, x0 + static_cast<float>(c) * kStep, y);
}

}  // namespace

void layout_container(const InventoryState& inv, uint32_t win_w, uint32_t win_h, uint32_t gui_scale, bool vanilla, ContainerLayout& out) {
    out = ContainerLayout{};
    if (!inv.any_window_open()) return;
    const float ww = static_cast<float>(win_w), wh = static_cast<float>(win_h);
    if (!vanilla) {
        layout_flat(inv, ww, wh, out);
        return;
    }
    struct Spot {
        int x, y;
    };
    std::vector<Spot> spots;
    const int n = static_cast<int>(inv.container_slot_count);
    const std::string& type = inv.container_type;
    Spot main{8, 84};
    int hotbar_y = 142;
    if (inv.container_window_id == 0) {
        out.texture = "inventory";
        out.show_inventory_label = false;
        out.title_x = 86.0f;
        out.title_y = 16.0f;
        spots.push_back({144, 36});
        for (int i = 0; i < 4; ++i) spots.push_back({88 + (i % 2) * 18, 26 + (i / 2) * 18});
        for (int i = 0; i < 4; ++i) spots.push_back({8, 8 + i * 18});
    } else if (type == "minecraft:crafting_table") {
        out.texture = "crafting_table";
        out.title_x = 28.0f;
        spots.push_back({124, 35});
        for (int i = 0; i < 9; ++i) spots.push_back({30 + (i % 3) * 18, 17 + (i / 3) * 18});
    } else if (type == "minecraft:furnace") {
        out.texture = "furnace";
        out.title_centered = true;
        spots = {{56, 17}, {56, 53}, {116, 35}};
    } else if (type == "minecraft:dispenser" || type == "minecraft:dropper") {
        out.texture = "dispenser";
        out.title_centered = true;
        for (int i = 0; i < 9; ++i) spots.push_back({62 + (i % 3) * 18, 17 + (i / 3) * 18});
    } else if (type == "minecraft:hopper") {
        out.texture = "hopper";
        out.tex_h = 133;
        main.y = 51;
        hotbar_y = 109;
        for (int i = 0; i < 5; ++i) spots.push_back({44 + i * 18, 20});
    } else if (type == "minecraft:anvil") {
        out.texture = "anvil";
        out.title_x = 60.0f;
        spots = {{27, 47}, {76, 47}, {134, 47}};
    } else if (type == "minecraft:enchanting_table") {
        out.texture = "enchanting_table";
        out.title_x = 12.0f;
        out.title_y = 5.0f;
        spots = {{15, 47}, {35, 47}};
    } else if (type == "minecraft:brewing_stand") {
        out.texture = "brewing_stand";
        out.title_centered = true;
        spots = {{56, 46}, {79, 53}, {102, 46}, {79, 17}};
    } else if (type == "minecraft:beacon") {
        out.texture = "beacon";
        out.tex_w = 230;
        out.tex_h = 219;
        out.show_title = out.show_inventory_label = false;
        main = {36, 137};
        hotbar_y = 195;
        spots = {{136, 110}};
    } else if (type == "minecraft:villager") {
        out.texture = "villager";
        out.title_centered = true;
        spots = {{36, 53}, {62, 53}, {120, 53}};
    } else if (type == "EntityHorse") {
        out.texture = "horse";
        spots = {{8, 18}, {8, 36}};
        for (int i = 2; i < n; ++i) spots.push_back({80 + ((i - 2) % 5) * 18, 18 + ((i - 2) / 5) * 18});
    } else if (n > 0 && n <= 54 && n % 9 == 0) {
        const int rows = n / 9;
        out.texture = "generic_54";
        out.chest_rows = rows;
        out.tex_h = static_cast<uint32_t>(114 + rows * 18);
        for (int i = 0; i < n; ++i) spots.push_back({8 + (i % 9) * 18, 18 + (i / 9) * 18});
        main.y = 103 + (rows - 4) * 18;
        hotbar_y = 161 + (rows - 4) * 18;
    }
    if (out.texture.empty() || (inv.container_window_id != 0 && static_cast<int>(spots.size()) != n)) {
        out = ContainerLayout{};
        layout_flat(inv, ww, wh, out);
        return;
    }
    const int first = inv.container_window_id == 0 ? 9 : n;
    std::vector<std::pair<int, Spot>> all;
    for (size_t i = 0; i < spots.size(); ++i) all.push_back({static_cast<int>(i), spots[i]});
    for (int i = 0; i < 27; ++i) all.push_back({first + i, {main.x + (i % 9) * 18, main.y + (i / 9) * 18}});
    for (int i = 0; i < 9; ++i) all.push_back({first + 27 + i, {main.x + i * 18, hotbar_y}});

    out.scale = std::clamp(gui_scale, 1u, GuiAssets::kMaxGuiScale);
    while (out.scale > 1u && (out.tex_w * out.scale > win_w || out.tex_h * out.scale > win_h)) --out.scale;
    const float k = static_cast<float>(out.scale);
    out.panel = {std::floor((ww - static_cast<float>(out.tex_w) * k) * 0.5f), std::floor((wh - static_cast<float>(out.tex_h) * k) * 0.5f),
                 static_cast<float>(out.tex_w) * k, static_cast<float>(out.tex_h) * k};
    for (const auto& [slot, p] : all) {
        const float x = out.panel.x + static_cast<float>(p.x) * k, y = out.panel.y + static_cast<float>(p.y) * k;
        // Hovering works up to the middle of the gap between two slots
        out.slots.push_back({static_cast<int16_t>(slot), x - k, y - k, 18.0f * k, 18.0f * k, x, y, 16.0f * k});
    }
}

void draw_item_icon(HudRenderer& hud, const ItemTextureAtlas& atlas, FaceStore& faces, float x, float y, float size,
                    const ItemStack& st, const ItemTileStyle& style) {
    if (st.empty()) return;
    if (st.id == 397 && st.damage == 3 && !st.skull_skin.empty() && (faces.face(st.skull_skin), faces.ready(st.skull_skin))) {
        const float inset = std::floor(size * 0.125f);
        hud.push_face(faces.face(st.skull_skin), x + inset, y + inset, size - 2.0f * inset);
    } else {
        const IconUV uv = atlas.lookup_named(st.id, st.damage, st.display_name);
        uint32_t tint = 0xFFFFFFFFu;
        if (uv.tint_fallback) tint = argb_to_abgr((item_meta_for(st.id, st.damage).rgba & 0x00FFFFFFu) | 0xFF000000u);
        if (st.leather_color != 0u && st.id >= 298 && st.id <= 301) tint = argb_to_abgr(st.leather_color | 0xFF000000u);
        hud.push_textured_rect(x, y, size, size, uv.u0, uv.v0, uv.u1, uv.v1, tint);
    }
    // RenderItem.renderItemOverlayIntoGUI
    const float u = std::max(1.0f, std::floor(size / 16.0f));
    const int max = item_max_damage(st.id);
    if (style.durability && max > 0 && st.damage > 0 && !st.unbreakable) {
        const float left = std::clamp(1.0f - static_cast<float>(st.damage) / static_cast<float>(max), 0.0f, 1.0f);
        const float bx = x + 2.0f * u, by = y + size - 3.0f * u;
        const uint32_t r = static_cast<uint32_t>(std::min(1.0f, 2.0f - 2.0f * left) * 255.0f), g = static_cast<uint32_t>(std::min(1.0f, 2.0f * left) * 255.0f);
        hud.push_rect(bx, by, 13.0f * u, 2.0f * u, 0xFF000000u);
        hud.push_rect(bx, by, std::round(13.0f * left) * u, u, 0xFF000000u | (g << 8) | r);
    }
    if (style.count && st.count != 1) {
        char cb[8];
        std::snprintf(cb, sizeof(cb), "%d", static_cast<int>(st.count));
        const float ts = style.text_scale;
        hud.push_text(x + size + ts - hud.text_width(cb, ts), y + size - 7.0f * ts, ts, st.count <= 0 ? 0xFF5555FFu : 0xFFFFFFFFu, cb);
    }
}

int draw_container(Ui& ui, const ItemTextureAtlas& atlas, FaceStore& faces, const InventoryState& inv, const ContainerLayout& lay,
                   const ContainerView& view) {
    HudRenderer& hud = ui.hud;
    const UiRect& p = lay.panel;
    const float k = static_cast<float>(lay.scale);
    const bool textured = !lay.texture.empty() && hud.gui_mut().load_container(lay.texture, lay.scale);
    const std::string& title = inv.container_window_id != 0 ? inv.container_title_fmt : std::string();
    int clicked_button = -1;
    const uint32_t label_col = 0xFF404040u;

    if (textured) {
        const GuiAssets& g = hud.gui();
        const uint32_t tw = std::min(lay.tex_w, 256u);
        if (lay.chest_rows > 0) {
            // GuiChest: the top with its rows, then the player's part from y = 126
            const uint32_t top = static_cast<uint32_t>(lay.chest_rows) * 18u + 17u;
            hud.push_part(p.x, p.y, p.w, static_cast<float>(top) * k, g.container_part(0, 0, tw, top));
            hud.push_part(p.x, p.y + static_cast<float>(top) * k, p.w, 96.0f * k, g.container_part(0, 126, tw, 96));
        } else {
            hud.push_part(p.x, p.y, p.w, p.h, g.container_part(0, 0, tw, lay.tex_h));
        }
        if (view.portrait) hud.push_part(p.x + 26.0f * k, p.y + 8.0f * k, 49.0f * k, 70.0f * k, GuiAssets::portrait_rect(lay.scale));
        if (lay.show_title) {
            const std::string_view t = inv.container_window_id != 0 ? std::string_view(title) : std::string_view("Crafting");
            const float tx = lay.title_centered ? std::floor((static_cast<float>(lay.tex_w) - hud.text_width(t)) * 0.5f) : lay.title_x;
            hud.push_text(p.x + tx * k, p.y + lay.title_y * k, k, label_col, t, false);
        }
        if (lay.show_inventory_label) hud.push_text(p.x + 8.0f * k, p.y + static_cast<float>(lay.tex_h - 94u) * k, k, label_col, "Inventory", false);

        auto part = [&](float x, float y, uint32_t sx, uint32_t sy, uint32_t w, uint32_t h) {
            if (w > 0 && h > 0) hud.push_part(p.x + x * k, p.y + y * k, static_cast<float>(w * lay.scale), static_cast<float>(h * lay.scale), g.container_part(sx, sy, w, h));
        };
        const auto& prop = inv.properties;
        if (lay.texture == "furnace") {
            const int total = prop[1] > 0 ? prop[1] : 200;
            if (prop[0] > 0) {
                const uint32_t f = static_cast<uint32_t>(std::clamp(prop[0] * 13 / total, 0, 13));
                part(56.0f, static_cast<float>(36u + 12u - std::min(f, 12u)), 176, 12u - std::min(f, 12u), 14, f + 1u);
            }
            if (prop[3] > 0) part(79, 34, 176, 14, static_cast<uint32_t>(std::clamp(prop[2] * 24 / prop[3], 0, 24)) + 1u, 16);
        } else if (lay.texture == "brewing_stand" && prop[0] > 0) {
            part(97, 16, 176, 0, 9, static_cast<uint32_t>(std::clamp(28 * (400 - prop[0]) / 400, 0, 28)));
        } else if (lay.texture == "enchanting_table") {
            for (int i = 0; i < 3; ++i) {
                const UiRect b{p.x + 60.0f * k, p.y + static_cast<float>(14 + 19 * i) * k, 108.0f * k, 19.0f * k};
                const int cost = prop[static_cast<size_t>(i)];
                if (cost <= 0) {
                    part(60, static_cast<float>(14 + 19 * i), 0, 185, 108, 19);
                    continue;
                }
                const bool hover = b.has(ui.mx, ui.my);
                part(60, static_cast<float>(14 + 19 * i), 0, hover ? 204 : 166, 108, 19);
                char lv[16];
                std::snprintf(lv, sizeof(lv), "%d", cost);
                hud.push_text(b.x + b.w - 2.0f * k - hud.text_width(lv, k), b.y + 9.0f * k, k, 0xFF20FF80u, lv);
                const int clue = prop[static_cast<size_t>(4 + i)];
                if (clue > 0 && enchantment_name(static_cast<int16_t>(clue & 255))) {
                    const std::string name = std::string(enchantment_name(static_cast<int16_t>(clue & 255))) + " " + roman_numeral(clue >> 8) + " ...?";
                    hud.push_text(b.x + 20.0f * k, b.y + 5.0f * k, k, 0xFF685E4Au, ui.fitted(name, 80.0f * k), false);
                }
                if (ui.take_click(b)) clicked_button = i;
            }
        }
    } else {
        hud.push_rect(p.x - 2.0f, p.y - 2.0f, p.w + 4.0f, p.h + 4.0f, view.panel_border);
        hud.push_rect(p.x, p.y, p.w, p.h, view.panel_bg);
        hud.push_text(p.x + 12.0f, p.y + 12.0f, 1.0f, view.header, inv.container_window_id != 0 ? std::string_view(title) : std::string_view("Inventory"));
    }

    const int16_t hov = lay.hit(ui.mx, ui.my);
    const ItemStack* hovered = nullptr;
    ItemTileStyle style;
    style.durability = view.durability;
    style.text_scale = textured ? k : 1.0f;
    const size_t drag_n = view.dragged ? view.dragged->size() : 0u;
    const int share = (drag_n > 1u && !inv.cursor_item.empty()) ? (view.drag_one_each ? 1 : inv.cursor_item.count / static_cast<int>(drag_n)) : 0;
    int handed_out = 0;
    for (const UiSlotRect& r : lay.slots) {
        if (!textured) hud.push_rect(r.x, r.y, r.w, r.h, r.window_slot == hov ? 0xEE585858u : 0xDD383838u);
        const ItemStack* st = inv.view_slot(r.window_slot);
        const bool in_drag = share > 0 && std::find(view.dragged->begin(), view.dragged->end(), r.window_slot) != view.dragged->end();
        if (in_drag) {
            // What the slot will hold once the button is released
            ItemStack shown = (st && !st->empty()) ? *st : inv.cursor_item;
            const int have = (st && !st->empty()) ? st->count : 0;
            const int put = std::min(share, shown.max_stack_size() - have);
            shown.count = static_cast<int8_t>(have + put);
            handed_out += put;
            draw_item_icon(hud, atlas, faces, r.ix, r.iy, r.isz, shown, style);
        } else if (st) {
            draw_item_icon(hud, atlas, faces, r.ix, r.iy, r.isz, *st, style);
        }
        if (textured && (r.window_slot == hov || in_drag)) hud.push_rect(r.ix, r.iy, r.isz, r.isz, 0x80FFFFFFu);
        if (r.window_slot == hov && st && !st->empty()) hovered = st;
    }
    if (!inv.cursor_item.empty()) {
        ItemStack held = inv.cursor_item;
        held.count = static_cast<int8_t>(held.count - handed_out);
        const float sz = lay.slots.empty() ? 32.0f : lay.slots[0].isz;
        if (held.count > 0) draw_item_icon(hud, atlas, faces, std::floor(ui.mx - sz * 0.5f), std::floor(ui.my - sz * 0.5f), sz, held, style);
    } else if (hovered) {
        static std::vector<std::string> lines;
        build_tooltip(*hovered, view.advanced_tooltips, lines);
        ui.tooltip(lines, ui.mx, ui.my);
    }
    return clicked_button;
}

}  // namespace ss
