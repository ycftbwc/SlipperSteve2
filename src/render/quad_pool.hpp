#pragma once

#include <cstdint>
#include <vector>

namespace ss {

struct QuadAlloc {
    uint32_t offset = 0;
    uint32_t capacity = 0;
    uint8_t cls = 0xFF;
    bool valid() const { return capacity > 0; }
};

// O(1) segregated-size-class quad allocator managing GPU SSBO offsets (no heap allocs per draw).
class QuadPool {
public:
    static constexpr uint32_t kNumClasses = 9;
    static constexpr uint32_t kClassCaps[kNumClasses] = {
        64u, 128u, 256u, 512u, 1024u, 2048u, 4096u, 8192u, 16384u};

    explicit QuadPool(uint32_t total_capacity = 3145728u) : total_cap_(total_capacity) {
        for (auto& fl : free_list_) fl.reserve(256);
    }

    void reset(uint32_t total_capacity = 0) {
        if (total_capacity > 0) total_cap_ = total_capacity;
        for (auto& fl : free_list_) fl.clear();
        bump_ = 0;
        used_quads_ = 0;
    }

    QuadAlloc alloc(uint32_t count) {
        if (count == 0u || count > kClassCaps[kNumClasses - 1u]) return {};

        uint8_t cls = 0;
        while (cls + 1u < kNumClasses && kClassCaps[cls] < count) ++cls;
        const uint32_t cap = kClassCaps[cls];

        if (!free_list_[cls].empty()) {
            const uint32_t off = free_list_[cls].back();
            free_list_[cls].pop_back();
            used_quads_ += cap;
            return {off, cap, cls};
        }

        if (bump_ + cap <= total_cap_) {
            const uint32_t off = bump_;
            bump_ += cap;
            used_quads_ += cap;
            return {off, cap, cls};
        }

        // Split a larger free block if bump space is exhausted
        for (uint8_t k = cls + 1u; k < kNumClasses; ++k) {
            if (free_list_[k].empty()) continue;
            const uint32_t off = free_list_[k].back();
            free_list_[k].pop_back();
            for (uint8_t s = k; s > cls; --s) {
                const uint32_t half = kClassCaps[s - 1u];
                free_list_[s - 1u].push_back(off + half);
            }
            used_quads_ += cap;
            return {off, cap, cls};
        }

        return {};
    }

    void free(QuadAlloc a) {
        if (!a.valid() || a.cls >= kNumClasses) return;
        used_quads_ -= a.capacity;
        free_list_[a.cls].push_back(a.offset);
    }

    uint32_t capacity() const { return total_cap_; }
    uint32_t used_quads() const { return used_quads_; }
    uint32_t bump_cursor() const { return bump_; }

private:
    uint32_t total_cap_ = 3145728u;
    uint32_t bump_ = 0;
    uint32_t used_quads_ = 0;
    std::vector<uint32_t> free_list_[kNumClasses];
};

// Exact-size best-fit range allocator with free-block coalescing (no size-class rounding waste).
// Used by the streaming TexturedWorldRenderer so large worlds never silently drop sections.
class RangePool {
public:
    explicit RangePool(uint32_t total_capacity = 0u) { reset(total_capacity); }

    void reset(uint32_t total_capacity = 0u) {
        if (total_capacity > 0u) total_cap_ = total_capacity;
        free_.clear();
        if (total_cap_ > 0u) free_.push_back({0u, total_cap_});
        used_ = 0;
    }

    QuadAlloc alloc(uint32_t count) {
        if (count == 0u) return {};
        size_t best = free_.size();
        uint32_t best_size = 0xFFFFFFFFu;
        for (size_t i = 0; i < free_.size(); ++i) {
            const uint32_t sz = free_[i].size;
            if (sz >= count && sz < best_size) {
                best = i;
                best_size = sz;
                if (sz == count) break;
            }
        }
        if (best == free_.size()) return {};
        Range& r = free_[best];
        QuadAlloc a{r.offset, count, 0};
        r.offset += count;
        r.size -= count;
        if (r.size == 0u) free_.erase(free_.begin() + static_cast<ptrdiff_t>(best));
        used_ += count;
        return a;
    }

    void free(QuadAlloc a) {
        if (!a.valid()) return;
        used_ = (used_ >= a.capacity) ? (used_ - a.capacity) : 0u;
        size_t lo = 0, hi = free_.size();
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (free_[mid].offset < a.offset) lo = mid + 1; else hi = mid;
        }
        const bool merge_prev = lo > 0 && free_[lo - 1].offset + free_[lo - 1].size == a.offset;
        const bool merge_next = lo < free_.size() && a.offset + a.capacity == free_[lo].offset;
        if (merge_prev && merge_next) {
            free_[lo - 1].size += a.capacity + free_[lo].size;
            free_.erase(free_.begin() + static_cast<ptrdiff_t>(lo));
        } else if (merge_prev) {
            free_[lo - 1].size += a.capacity;
        } else if (merge_next) {
            free_[lo].offset = a.offset;
            free_[lo].size += a.capacity;
        } else {
            free_.insert(free_.begin() + static_cast<ptrdiff_t>(lo), Range{a.offset, a.capacity});
        }
    }

    void grow(uint32_t new_capacity) {
        if (new_capacity <= total_cap_) return;
        const uint32_t extra = new_capacity - total_cap_;
        if (!free_.empty() && free_.back().offset + free_.back().size == total_cap_) {
            free_.back().size += extra;
        } else {
            free_.push_back({total_cap_, extra});
        }
        total_cap_ = new_capacity;
    }

    uint32_t capacity() const { return total_cap_; }
    uint32_t used_quads() const { return used_; }
    uint32_t alloc_failures() const { return alloc_failures_; }
    void note_failure() { ++alloc_failures_; }

private:
    struct Range {
        uint32_t offset;
        uint32_t size;
    };
    uint32_t total_cap_ = 0;
    uint32_t used_ = 0;
    uint32_t alloc_failures_ = 0;
    std::vector<Range> free_;
};

}  // namespace ss
