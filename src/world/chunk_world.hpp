#pragma once

#include "render/greedy_mesher.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ss {

struct ChunkCoord {
    int32_t cx = 0;
    int32_t cz = 0;
    bool operator==(const ChunkCoord& o) const { return cx == o.cx && cz == o.cz; }
};

struct ChunkCoordHash {
    size_t operator()(const ChunkCoord& c) const {
        const uint64_t a = static_cast<uint32_t>(c.cx);
        const uint64_t b = static_cast<uint32_t>(c.cz);
        uint64_t h = (a << 32) | b;
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        h *= 0x94d049bb133111ebULL;
        h ^= h >> 31;
        return static_cast<size_t>(h);
    }
};

struct SectionKey {
    int32_t cx = 0;
    int32_t sy = 0;
    int32_t cz = 0;
    bool operator==(const SectionKey& o) const { return cx == o.cx && sy == o.sy && cz == o.cz; }
};

struct SectionKeyHash {
    size_t operator()(const SectionKey& k) const {
        uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(k.cx)) * 73856093ULL ^
                     static_cast<uint64_t>(static_cast<uint32_t>(k.sy)) * 19349663ULL ^
                     static_cast<uint64_t>(static_cast<uint32_t>(k.cz)) * 83492791ULL;
        return static_cast<size_t>(h);
    }
};

struct ChunkColumn16 {
    int32_t cx = 0;
    int32_t cz = 0;
    std::unique_ptr<uint16_t[]> sections[16];     // 4096 uint16 block states (id<<4 | meta) when allocated
    std::unique_ptr<uint8_t[]> block_light[16];   // 2048 B nibble array per section (4 bits/block)
    std::unique_ptr<uint8_t[]> sky_light[16];     // 2048 B nibble array per section (4 bits/block)
    uint8_t biomes[256]{};                        // 16x16 column biomes (default 1 = Plains)
    uint16_t non_air_count[16]{};
    uint16_t dirty_mask = 0;
    uint16_t priority_dirty_mask = 0;
    bool has_skylight = true;
    uint64_t loaded_ns = 0;

    ChunkColumn16() { std::memset(biomes, 1, sizeof(biomes)); }

    static constexpr size_t idx(int lx, int ly, int lz) {
        return static_cast<size_t>((ly * 16 + lz) * 16 + lx);
    }

    uint16_t get_state(int lx, int wy, int lz) const {
        if (wy < 0 || wy >= 256) return 0u;
        const int sy = wy >> 4;
        if (!sections[sy]) return 0u;
        return sections[sy][idx(lx, wy & 15, lz)];
    }

    uint8_t get_block_light(int lx, int wy, int lz) const {
        if (wy < 0 || wy >= 256) return 0u;
        const int sy = wy >> 4;
        if (!block_light[sy]) return 0u;
        const size_t i = idx(lx, wy & 15, lz);
        const uint8_t b = block_light[sy][i >> 1];
        return (i & 1u) ? static_cast<uint8_t>((b >> 4) & 0xFu) : static_cast<uint8_t>(b & 0xFu);
    }

    uint8_t get_sky_light(int lx, int wy, int lz) const {
        if (!has_skylight || wy < 0) return 0u;
        if (wy >= 256) return 15u;
        const int sy = wy >> 4;
        if (!sky_light[sy]) return 15u;
        const size_t i = idx(lx, wy & 15, lz);
        const uint8_t b = sky_light[sy][i >> 1];
        return (i & 1u) ? static_cast<uint8_t>((b >> 4) & 0xFu) : static_cast<uint8_t>(b & 0xFu);
    }

    void set_block_light(int lx, int wy, int lz, uint8_t v) {
        if (wy < 0 || wy >= 256) return;
        const int sy = wy >> 4;
        if (!block_light[sy]) {
            if (v == 0u) return;
            block_light[sy] = std::make_unique<uint8_t[]>(2048);
            std::memset(block_light[sy].get(), 0, 2048);
        }
        const size_t i = idx(lx, wy & 15, lz);
        uint8_t& b = block_light[sy][i >> 1];
        const uint8_t val = static_cast<uint8_t>(v & 0xFu);
        b = (i & 1u) ? static_cast<uint8_t>((b & 0x0Fu) | (val << 4)) : static_cast<uint8_t>((b & 0xF0u) | val);
    }

    void set_sky_light(int lx, int wy, int lz, uint8_t v) {
        if (wy < 0 || wy >= 256) return;
        const int sy = wy >> 4;
        if (!sky_light[sy]) {
            sky_light[sy] = std::make_unique<uint8_t[]>(2048);
            std::memset(sky_light[sy].get(), 0xFF, 2048);
        }
        const size_t i = idx(lx, wy & 15, lz);
        uint8_t& b = sky_light[sy][i >> 1];
        const uint8_t val = static_cast<uint8_t>(v & 0xFu);
        b = (i & 1u) ? static_cast<uint8_t>((b & 0x0Fu) | (val << 4)) : static_cast<uint8_t>((b & 0xF0u) | val);
    }

    uint8_t get_biome(int lx, int lz) const { return biomes[(lz & 15) * 16 + (lx & 15)]; }
    void set_biome(int lx, int lz, uint8_t b) { biomes[(lz & 15) * 16 + (lx & 15)] = b; }

    // Returns true if the section became all-air and was freed.
    bool set_state(int lx, int wy, int lz, uint16_t state);
};

class ChunkWorld {
public:
    void clear();
    uint32_t generation() const { return generation_; }
    uint32_t edit_version() const { return edit_version_; }

    bool apply_map_chunk(const uint8_t* data, size_t size);
    bool apply_map_chunk_bulk(const uint8_t* data, size_t size);
    bool apply_multi_block_change(const uint8_t* data, size_t size);
    bool apply_block_change(const uint8_t* data, size_t size);
    bool handle_packet(int32_t packet_id, const uint8_t* data, size_t size);

    uint16_t get_block_state(int wx, int wy, int wz) const;
    bool set_block_state(int wx, int wy, int wz, uint16_t state);
    uint8_t get_block_light(int wx, int wy, int wz) const;
    uint8_t get_sky_light(int wx, int wy, int wz) const;
    uint8_t get_biome(int wx, int wz) const;
    void set_block_light(int wx, int wy, int wz, uint8_t v);
    void set_sky_light(int wx, int wy, int wz, uint8_t v);
    void set_biome(int wx, int wz, uint8_t b);
    ChunkColumn16& ensure_chunk(int32_t cx, int32_t cz) { return get_or_create(cx, cz); }
    const std::unordered_map<ChunkCoord, ChunkColumn16, ChunkCoordHash>& all_chunks() const { return chunks_; }
    const ChunkColumn16* find_chunk(int32_t cx, int32_t cz) const;

    // L1d-friendly padded snapshot for off-thread textured world meshing (zero ChunkWorld hash lookups).
    struct PaddedTexturedSection {
        uint16_t blocks[18 * 18 * 18]{};
        uint8_t sky_light[18 * 18 * 18]{};
        uint8_t block_light[18 * 18 * 18]{};
        uint8_t biomes[20 * 20]{};  // lx,lz in [-2..17] for 5x5 biome blend
        bool has_skylight = true;

        static constexpr size_t index(int px, int py, int pz) {
            return static_cast<size_t>((py * 18 + pz) * 18 + px);
        }
        static constexpr size_t biome_index(int bx, int bz) {
            return static_cast<size_t>((bz + 2) * 20 + (bx + 2));
        }
        uint16_t block(int lx, int ly, int lz) const {
            return blocks[index(lx + 1, ly + 1, lz + 1)];
        }
        uint8_t sky(int lx, int ly, int lz) const {
            return sky_light[index(lx + 1, ly + 1, lz + 1)];
        }
        uint8_t blk(int lx, int ly, int lz) const {
            return block_light[index(lx + 1, ly + 1, lz + 1)];
        }
        uint8_t biome(int lx, int lz) const {
            return biomes[biome_index(std::clamp(lx, -2, 17), std::clamp(lz, -2, 17))];
        }
    };

    struct DirtyTexturedSnapshot {
        SectionKey key;
        uint32_t generation = 0;
        uint32_t seq = 0;      // later snapshots have higher numbers
        bool urgent = false;   // a block somebody just placed or broke
        PaddedTexturedSection padded;
    };

    // Collects up to `max_jobs` dirty sections, clears their dirty flags, and snapshots
    // L1d-sized PaddedSections ready for worker threads.
    struct DirtySnapshot {
        SectionKey key;
        PaddedSection padded;
    };
    void pop_dirty_snapshots(
        size_t max_jobs, std::vector<DirtySnapshot>& out,
        int32_t cam_cx, int32_t cam_sy, int32_t cam_cz);
    void pop_dirty_snapshots(size_t max_jobs, std::vector<DirtySnapshot>& out) {
        pop_dirty_snapshots(max_jobs, out, 0, 4, 0);
    }
    void pop_dirty_textured_snapshots(
        size_t max_jobs, std::vector<DirtyTexturedSnapshot>& out,
        int32_t cam_cx, int32_t cam_sy, int32_t cam_cz);
    void build_padded_textured_snapshot(int32_t cx, int32_t sy, int32_t cz, PaddedTexturedSection& out) const;

    size_t chunk_count() const { return chunks_.size(); }
    /// How long a new column waits for its neighbors before it is built.
    void set_settle_time(uint64_t ns) { settle_ns_ = ns; }
    bool has_section(const SectionKey& k) const {
        const auto it = chunks_.find({k.cx, k.cz});
        return it != chunks_.end() && k.sy >= 0 && k.sy < 16 && it->second.sections[k.sy] != nullptr;
    }
    const std::vector<SectionKey>& take_unloaded_sections() { return unloaded_sections_; }
    void clear_unloaded_sections() { unloaded_sections_.clear(); }
    const std::vector<SectionKey>& air_sections() const { return air_sections_; }
    void clear_air_sections() { air_sections_.clear(); }
    void mark_all_dirty();  // after a setting that changes how blocks are built

private:
    void invalidate_chunk_cache() const {
        for (int i = 0; i < 4; ++i) chunk_cache_[i].valid = false;
    }
    ChunkColumn16& get_or_create(int32_t cx, int32_t cz);
    void mark_dirty_with_neighbors(int32_t cx, int32_t sy, int32_t cz);
    void mark_block_dirty(int wx, int wy, int wz);
    void refresh_light_after_edit(int wx, int wy, int wz, uint16_t state);
    void unload_chunk(int32_t cx, int32_t cz);
    bool parse_chunk_column_payload(
        ChunkColumn16& col, uint16_t bitmask, bool continuous, bool has_skylight,
        const uint8_t* ptr, size_t avail, size_t& consumed);

    struct ChunkCacheSlot {
        int32_t cx = 0;
        int32_t cz = 0;
        const ChunkColumn16* ptr = nullptr;
        bool valid = false;
    };

    struct DirtyCandidate {
        uint64_t priority_key = 0;
        ChunkColumn16* col = nullptr;
        int32_t sy = 0;
    };

    uint32_t generation_ = 1;
    uint32_t edit_version_ = 1;
    uint32_t clean_version_ = 0;  // edit_version_ at which no section was waiting to be meshed
    std::unordered_map<ChunkCoord, ChunkColumn16, ChunkCoordHash> chunks_;
    mutable ChunkCacheSlot chunk_cache_[4]{};
    uint32_t snapshot_seq_ = 0;
    uint64_t settle_ns_ = 0;
    std::vector<SectionKey> unloaded_sections_;
    std::vector<SectionKey> air_sections_;
    std::vector<DirtyCandidate> dirty_candidates_;
};

}  // namespace ss
