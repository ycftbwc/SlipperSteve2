#pragma once

#include "net/skin_store.hpp"
#include "render/hud_renderer.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace ss {

/// Player heads for the HUD: downloads skins in the background and keeps their faces in the GUI atlas.
class FaceStore {
public:
    /// Atlas index of the face; Steve or Alex until the skin has arrived.
    uint32_t face(const std::string& skin_hash, bool alex = false) {
        const uint32_t fallback = alex ? 1u : 0u;
        if (skin_hash.empty()) return fallback;
        const auto [it, fresh] = slots_.try_emplace(skin_hash);
        if (fresh) {
            it->second.index = next_;
            // A full atlas starts over; whoever had the slot is asked for again when seen
            if (++next_ >= GuiAssets::kMaxFaces) {
                const std::string hash = skin_hash;
                slots_.clear();
                slots_[hash].index = 2;
                next_ = 3;
                store_.request(hash, false);
                return fallback;
            }
            store_.request(skin_hash, false);
            return fallback;
        }
        return it->second.ready ? it->second.index : fallback;
    }

    bool ready(const std::string& skin_hash) const {
        const auto it = slots_.find(skin_hash);
        return it != slots_.end() && it->second.ready;
    }

    void pump(HudRenderer& hud) {
        SkinStore::Image im;
        for (int i = 0; i < 4 && store_.poll(im); ++i) {
            const auto it = slots_.find(im.hash);
            if (it == slots_.end() || im.rgba.empty()) continue;
            hud.gui_mut().set_face(it->second.index, im.rgba.data());
            it->second.ready = true;
        }
    }

private:
    struct Slot {
        uint32_t index = 0;
        bool ready = false;
    };
    SkinStore store_;
    std::unordered_map<std::string, Slot> slots_;
    uint32_t next_ = 2;
};

}  // namespace ss
