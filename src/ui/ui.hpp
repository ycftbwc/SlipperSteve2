#pragma once

#include "core/text_edit.hpp"
#include "platform/wayland_window.hpp"
#include "render/hud_renderer.hpp"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ss {

struct UiRect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    bool has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

/// 0xRRGGBB to the HUD's 0xAABBGGRR.
constexpr uint32_t hud_rgb(uint32_t rgb, uint32_t alpha = 255u) {
    return (std::min(alpha, 255u) << 24) | ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
}

constexpr uint32_t with_alpha(uint32_t abgr, float a) {
    const float v = static_cast<float>(abgr >> 24) * std::clamp(a, 0.0f, 1.0f);
    return (abgr & 0xFFFFFFu) | (static_cast<uint32_t>(v + 0.5f) << 24);
}

/// Widgets that are drawn and answered in the same call. One frame of input goes in, clicks are handed out once.
class Ui {
public:
    explicit Ui(HudRenderer& renderer) : hud(renderer) {}

    HudRenderer& hud;
    float w = 0.0f, h = 0.0f;    // window size in pixels
    uint32_t s = 1;              // pixels per GUI pixel
    float mx = 0.0f, my = 0.0f;
    bool lmb_down = false;
    bool shift = false, ctrl = false;
    int scroll = 0;              // wheel steps, positive = down
    std::vector<MouseEvent> clicks;
    std::vector<KeyEvent> keys;
    std::string tip;       // tooltip of whatever the mouse is over
    bool clicked_something = false;  // for the click sound

    float dt = 0.016f;     // seconds since the last frame
    bool smooth = true;    // hover effects glide

    float k() const { return static_cast<float>(s); }

    /// 0..1, how long the mouse has been on something. Remembered between frames by its place on the screen.
    float heat(const UiRect& r, bool hot) const {
        if (!smooth) return hot ? 1.0f : 0.0f;
        const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(r.x * 2.0f)) << 32) ^ (static_cast<uint64_t>(static_cast<uint32_t>(r.y * 2.0f)) << 12) ^ static_cast<uint64_t>(r.w);
        static std::unordered_map<uint64_t, float> store;
        auto it = store.find(key);
        if (it == store.end()) {
            if (!hot) return 0.0f;
            if (store.size() > 512u) store.clear();
            it = store.emplace(key, 0.0f).first;
        }
        it->second += ((hot ? 1.0f : 0.0f) - it->second) * (1.0f - std::exp(-dt * 20.0f));
        const float v = it->second;
        if (!hot && v < 0.01f) store.erase(it);
        return v;
    }

    bool take_click(const UiRect& r, uint32_t button = BTN_LEFT) {
        for (MouseEvent& e : clicks) {
            if (e.pressed && e.button == button && r.has(e.x, e.y)) {
                e.pressed = false;
                clicked_something = true;
                return true;
            }
        }
        return false;
    }
    bool take_key(uint32_t code) {
        for (auto it = keys.begin(); it != keys.end(); ++it) {
            if (it->pressed && it->evdev_code == code) {
                keys.erase(it);
                return true;
            }
        }
        return false;
    }

    void text(float x, float y, std::string_view t, uint32_t rgba = 0xFFFFFFFFu, bool shadow = true) { hud.push_text(x, y, k(), rgba, t, shadow); }
    void centered(float cx, float y, std::string_view t, uint32_t rgba = 0xFFFFFFFFu, float scale = 1.0f) {
        const float sc = k() * scale;
        hud.push_text(std::floor(cx - hud.text_width(t, sc) * 0.5f), y, sc, rgba, t);
    }
    /// Shortened with dots when it does not fit.
    std::string fitted(std::string_view t, float max_w) {
        if (hud.text_width(t, k()) <= max_w) return std::string(t);
        std::string out(t);
        while (!out.empty() && hud.text_width(out + "...", k()) > max_w) out.resize(utf8_prev(out, out.size()));
        return out + "...";
    }

    /// GuiButton from the resource pack: the left and right halves of the 200 px wide texture, so any width works.
    void button_face(const UiRect& r, GuiAssets::Sprite look, uint32_t tint = 0xFFFFFFFFu) {
        if (!hud.gui().has_sprites || s > GuiAssets::kMaxGuiScale) {
            const uint32_t c = with_alpha(look == GuiAssets::BUTTON_HOVER ? 0xEE8A6A4Au : look == GuiAssets::BUTTON ? 0xEE505050u : 0xEE2C2C2Cu, static_cast<float>(tint >> 24) / 255.0f);
            hud.push_rect(r.x, r.y, r.w, r.h, c);
            hud.push_border(r.x, r.y, r.w, r.h, std::max(1.0f, k() * 0.5f), 0xFF101010u);
            return;
        }
        const GuiAssets::Rect src = hud.gui().sprite(look, s);
        const float src_h = static_cast<float>(src.h);
        const float left = std::min(std::ceil(r.w * 0.5f), static_cast<float>(src.w) * 0.5f);
        const float right = std::min(r.w - left, static_cast<float>(src.w) * 0.5f);
        // Shorter than the texture: keep its top and bottom edge
        const float top = std::min(std::ceil(r.h * 0.5f), src_h), bottom = std::min(r.h - top, src_h);
        auto part = [&](float x, float y, float pw, float ph, float sx, float sy) {
            hud.push_part(x, y, pw, ph, {static_cast<uint16_t>(src.x + sx), static_cast<uint16_t>(src.y + sy), static_cast<uint16_t>(pw), static_cast<uint16_t>(ph)}, tint);
        };
        for (const auto& [y, ph, sy] : {std::array<float, 3>{r.y, top, 0.0f}, std::array<float, 3>{r.y + r.h - bottom, bottom, src_h - bottom}}) {
            // Wider than the texture: repeat the middle
            part(r.x, y, left, ph, 0.0f, sy);
            float x = r.x + left;
            const float end = r.x + r.w - right;
            while (x < end - 0.5f) {
                const float pw = std::min(end - x, static_cast<float>(src.w) * 0.5f);
                part(x, y, pw, ph, static_cast<float>(src.w) * 0.25f, sy);
                x += pw;
            }
            part(r.x + r.w - right, y, right, ph, static_cast<float>(src.w) - right, sy);
        }
    }

    bool button(const UiRect& r, std::string_view label, bool enabled = true, std::string_view help = {}) {
        const bool hover = r.has(mx, my);
        button_face(r, enabled ? GuiAssets::BUTTON : GuiAssets::BUTTON_OFF);
        const float warm = enabled ? heat(r, hover) : 0.0f;
        if (warm > 0.01f) button_face(r, GuiAssets::BUTTON_HOVER, with_alpha(0xFFFFFFFFu, warm));
        const uint32_t col = !enabled ? 0xFFA0A0A0u : hover ? 0xFFA0FFFFu : 0xFFE0E0E0u;
        centered(r.x + r.w * 0.5f, r.y + std::floor((r.h - 8.0f * k()) * 0.5f), fitted(label, r.w - 8.0f * k()), col);
        if (hover && !help.empty()) tip = help;
        return enabled && take_click(r);
    }

    /// GuiOptionSlider. Returns true while `t` (0..1) changes.
    bool slider(const UiRect& r, std::string_view label, float& t, std::string_view help = {}) {
        const bool hover = r.has(mx, my);
        button_face(r, GuiAssets::BUTTON_OFF);
        const float knob = 8.0f * k();
        if (take_click(r)) drag_ = r;
        bool changed = false;
        const bool mine = lmb_down && drag_.w > 0.0f && drag_.x == r.x && drag_.y == r.y;
        if (mine) {
            const float v = std::clamp((mx - r.x - knob * 0.5f) / (r.w - knob), 0.0f, 1.0f);
            changed = v != t;
            t = v;
        }
        button_face({r.x + std::floor(t * (r.w - knob)), r.y, knob, r.h}, hover || mine ? GuiAssets::BUTTON_HOVER : GuiAssets::BUTTON);
        centered(r.x + r.w * 0.5f, r.y + std::floor((r.h - 8.0f * k()) * 0.5f), fitted(label, r.w - 8.0f * k()), hover ? 0xFFA0FFFFu : 0xFFE0E0E0u);
        if (hover && !help.empty()) tip = help;
        return changed;
    }

    /// Feeds typed keys into `edit` while focused. Enter, Escape and Tab stay in `keys`.
    void type_into(TextEdit& edit, WaylandWindow& window) {
        for (auto it = keys.begin(); it != keys.end();) {
            const KeyEvent& e = *it;
            bool used = e.pressed;
            if (!e.pressed) used = false;
            else if (e.evdev_code == KEY_ENTER || e.evdev_code == KEY_KPENTER || e.evdev_code == KEY_ESC || e.evdev_code == KEY_TAB ||
                     e.evdev_code == KEY_UP || e.evdev_code == KEY_DOWN || e.evdev_code == KEY_PAGEUP || e.evdev_code == KEY_PAGEDOWN) used = false;
            else if (e.evdev_code == KEY_BACKSPACE) edit.backspace(ctrl);
            else if (e.evdev_code == KEY_DELETE) edit.del(ctrl);
            else if (e.evdev_code == KEY_LEFT) edit.left(ctrl);
            else if (e.evdev_code == KEY_RIGHT) edit.right(ctrl);
            else if (e.evdev_code == KEY_HOME) edit.home();
            else if (e.evdev_code == KEY_END) edit.end();
            else if (ctrl && e.evdev_code == KEY_V) edit.insert(window.clipboard_text());
            else if (ctrl && (e.evdev_code == KEY_C || e.evdev_code == KEY_X)) {
                window.set_clipboard_text(edit.text);
                if (e.evdev_code == KEY_X) edit.clear();
            } else if (!ctrl) edit.insert(e.utf8);
            it = used ? keys.erase(it) : it + 1;
        }
    }

    /// Part of `edit` around the caret that fits, with a blinking caret.
    void edit_text(const TextEdit& edit, float x, float y, float max_w, float scale, uint32_t rgba, bool focused, uint64_t now_ns) {
        size_t from = 0;
        const std::string_view all = edit.text;
        while (from < edit.caret && hud.text_width(all.substr(from, edit.caret - from), scale) > max_w - 4.0f * scale) from = utf8_next(all, from);
        size_t to = all.size();
        while (to > edit.caret && hud.text_width(all.substr(from, to - from), scale) > max_w) to = utf8_prev(all, to);
        hud.push_text(x, y, scale, rgba, all.substr(from, to - from));
        if (focused && (now_ns / 400000000ULL) % 2u == 0u) {
            const float cx = x + hud.text_width(all.substr(from, edit.caret - from), scale);
            if (edit.caret == all.size()) hud.push_rect(cx, y + 7.0f * scale, 5.0f * scale, scale, rgba);
            else hud.push_rect(cx, y - scale, std::max(1.0f, scale * 0.5f), 10.0f * scale, rgba);
        }
    }

    void field(const UiRect& r, const TextEdit& edit, bool focused, uint64_t now_ns, std::string_view placeholder = {}) {
        hud.push_rect(r.x, r.y, r.w, r.h, 0xFF000000u);
        hud.push_border(r.x, r.y, r.w, r.h, k(), focused ? 0xFFFFFFFFu : 0xFFA0A0A0u);
        const float ty = r.y + std::floor((r.h - 8.0f * k()) * 0.5f);
        if (edit.text.empty() && !placeholder.empty()) text(r.x + 4.0f * k(), ty, placeholder, 0xFF707070u);
        edit_text(edit, r.x + 4.0f * k(), ty, r.w - 8.0f * k(), k(), 0xFFE0E0E0u, focused, now_ns);
    }

    /// Dark purple box with vanilla's border (GuiScreen.drawHoveringText), kept inside the window.
    void tooltip(const std::vector<std::string>& lines, float x, float y) {
        if (lines.empty()) return;
        const float u = k();
        float tw = 0.0f;
        for (const std::string& l : lines) tw = std::max(tw, hud.text_width(l, u));
        const float th = (static_cast<float>(lines.size()) * 10.0f + (lines.size() > 1u ? 2.0f : 0.0f) - 2.0f) * u;
        float bx = x + 12.0f * u, by = y - 12.0f * u;
        if (bx + tw + 4.0f * u > w) bx = std::max(4.0f * u, x - 16.0f * u - tw);
        by = std::clamp(by, 4.0f * u, std::max(4.0f * u, h - th - 4.0f * u));
        const uint32_t bg = 0xF0100010u;
        hud.push_rect(bx - 3.0f * u, by - 4.0f * u, tw + 6.0f * u, th + 8.0f * u, bg);
        hud.push_rect(bx - 4.0f * u, by - 3.0f * u, u, th + 6.0f * u, bg);
        hud.push_rect(bx + tw + 3.0f * u, by - 3.0f * u, u, th + 6.0f * u, bg);
        const uint32_t top = 0x50FF0050u, bottom = 0x507F0028u;
        hud.push_rect(bx - 3.0f * u, by - 3.0f * u, tw + 6.0f * u, u, top);
        hud.push_rect(bx - 3.0f * u, by + th + 2.0f * u, tw + 6.0f * u, u, bottom);
        hud.push_gradient(bx - 3.0f * u, by - 2.0f * u, u, th + 4.0f * u, top, bottom);
        hud.push_gradient(bx + tw + 2.0f * u, by - 2.0f * u, u, th + 4.0f * u, top, bottom);
        float ty = by;
        for (size_t i = 0; i < lines.size(); ++i) {
            hud.push_text(bx, ty, u, 0xFFFFFFFFu, lines[i]);
            ty += (i == 0 ? 12.0f : 10.0f) * u;
        }
    }

    void set_drag(const UiRect& r) { drag_ = r; }
    UiRect drag() const { return drag_; }
    /// Keeps the grabbed slider between frames.
    void carry(UiRect& store) {
        if (!lmb_down) drag_ = {};
        store = drag_;
    }

private:
    UiRect drag_{};
};

}  // namespace ss
