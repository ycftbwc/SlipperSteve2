#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace ss {

enum class SoundCue : uint8_t {
    Hit = 0,
    Crit = 1,
    Hurt = 2,
    Block = 3,
    StepGrass = 4,
    StepStone = 5,
    StepWood = 6,
    StepSand = 7,
    StepWater = 8,
    SwordSwing = 9,
    MenuClick = 10,
};

/// Generates crisp 44.1 kHz 16-bit mono PCM waveforms for combat, footsteps, UI & environment cues.
std::vector<int16_t> generate_cue_pcm(SoundCue cue);

/// Asynchronous zero-blocking audio cue engine with optional subtle Schroeder cave reverb.
/// Strict no-op under --no-audio / --headless.
class SoundCueEngine {
public:
    SoundCueEngine() = default;
    ~SoundCueEngine();

    SoundCueEngine(const SoundCueEngine&) = delete;
    SoundCueEngine& operator=(const SoundCueEngine&) = delete;

    bool init(bool enabled);
    void destroy();

    void play(SoundCue cue);
    void set_cave_reverb(float amount);  // 0.0 (open sky) .. 1.0 (deep cave echo)
    bool is_ready() const { return ready_.load(std::memory_order_acquire); }

private:
    void worker_loop();

    static constexpr uint32_t kNumCues = 11;
    static constexpr uint32_t kRingSize = 16;

    std::atomic<bool> ready_{false};
    std::atomic<bool> stop_{false};
    std::atomic<float> cave_reverb_{0.0f};
    std::atomic<uint32_t> write_idx_{0};
    std::atomic<uint32_t> read_idx_{0};
    std::atomic<uint8_t> ring_[kRingSize]{};

    std::vector<int16_t> pcm_[kNumCues];
    std::vector<std::vector<int16_t>> variants_[kNumCues];
    uint32_t variant_rr_[kNumCues]{};
    uint64_t last_cue_ns_[kNumCues]{};
    std::mutex wake_mu_;
    std::condition_variable wake_cv_;
    std::thread worker_;
};

}  // namespace ss
