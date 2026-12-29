#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace ss {

enum class SoundCue : uint8_t {
    Hit = 0,
    Crit = 1,
    Hurt = 2,
    Block = 3,       // dig/wood
    StepGrass = 4,
    StepStone = 5,
    StepWood = 6,
    StepSand = 7,
    StepWater = 8,
    SwordSwing = 9,
    MenuClick = 10,
    DigGrass = 11,
    DigStone = 12,
    DigSand = 13,
    DigGravel = 14,
    DigGlass = 15,
    DigSnow = 16,
    DigCloth = 17,
    Bow = 18,
    BowHit = 19,
    Pop = 20,
    Orb = 21,
    LevelUp = 22,
    Eat = 23,
    Explode = 24,
    ChestOpen = 25,
    ChestClose = 26,
    DoorOpen = 27,
    DoorClose = 28,
    NotePling = 29,
    NoteHarp = 30,
    Fizz = 31,
    BreakTool = 32,
    Anvil = 33,
    Portal = 34,
    Fire = 35,
    Teleport = 36,
    Splash = 37,
};

/// Generates crisp 44.1 kHz 16-bit mono PCM waveforms as fallback when vanilla_sounds.bin is absent.
std::vector<int16_t> generate_cue_pcm(SoundCue cue);

/// Maps a Protocol 47 (Minecraft 1.8.9) or ViaVersion S29 SoundEffect name to a SoundCue.
bool map_mc189_sound_name(std::string_view name, SoundCue& out_cue);

/// Maps a broken/placed Minecraft 1.8.9 block ID to its authentic material dig sound cue.
SoundCue dig_cue_for_block(uint16_t block_id);

/// Asynchronous 16-voice polyphonic 48 kHz stereo audio mixer with Schroeder cave reverb,
/// underwater muffled low-pass, PipeWire idle wake lead-in, and pa_simple_drain.
/// Strict no-op under --no-audio / --headless.
class SoundCueEngine {
public:
    SoundCueEngine() = default;
    ~SoundCueEngine();

    SoundCueEngine(const SoundCueEngine&) = delete;
    SoundCueEngine& operator=(const SoundCueEngine&) = delete;

    bool init(bool enabled);
    void destroy();

    void play(SoundCue cue, float volume = 1.0f, float pitch = 1.0f);
    void set_master_volume(float vol_01);  // 0.0 (mute) .. 1.0 (full), default 0.30
    float master_volume() const { return master_volume_.load(std::memory_order_relaxed); }
    static bool is_ui_cue(SoundCue cue);
    void set_cave_reverb(float amount);  // 0.0 (open sky) .. 1.0 (deep cave echo)
    void set_underwater(bool uw);
    // AUD-02 / AUD-05: layered ambience beds + horror ducking/stingers (no-op when disabled / --no-audio).
    void set_ambience(float rain, float wind, float water_near, float cave_depth, bool horror_mode);
    bool is_ready() const { return ready_.load(std::memory_order_acquire); }

private:
    void worker_loop();

    static constexpr uint32_t kNumCues = 38;
    static constexpr uint32_t kRingSize = 64;

    std::atomic<bool> ready_{false};
    std::atomic<bool> stop_{false};
    std::atomic<float> master_volume_{0.30f};
    std::atomic<float> cave_reverb_{0.0f};
    std::atomic<bool> underwater_{false};
    std::atomic<float> amb_rain_{0.0f};
    std::atomic<float> amb_wind_{0.0f};
    std::atomic<float> amb_water_{0.0f};
    std::atomic<float> amb_cave_{0.0f};
    std::atomic<bool> amb_horror_{false};
    std::atomic<uint32_t> write_idx_{0};
    std::atomic<uint32_t> read_idx_{0};
    std::atomic<uint32_t> ring_[kRingSize]{};

    std::vector<int16_t> pcm_[kNumCues];
    std::vector<std::vector<int16_t>> variants_[kNumCues];
    uint32_t variant_rr_[kNumCues]{};
    uint64_t last_cue_ns_[kNumCues]{};
    std::mutex wake_mu_;
    std::condition_variable wake_cv_;
    std::thread worker_;
};

}  // namespace ss
