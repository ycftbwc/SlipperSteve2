#include "audio/sound_cues.hpp"
#include "core/clock.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

namespace ss {

namespace {

constexpr uint32_t kSrcRate = 44100;
constexpr uint32_t kOutRate = 48000;
constexpr size_t kMixFrames = 480;  // 10 ms at 48 kHz
constexpr double kTwoPi = 6.28318530717958647692;

struct PaSampleSpec {
    int32_t format;    // PA_SAMPLE_S16LE == 3
    uint32_t rate;
    uint8_t channels;
};

struct PaBufferAttr {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
};

using PaSimpleNewFn = void* (*)(
    const char* server, const char* name, int32_t dir, const char* dev,
    const char* stream_name, const PaSampleSpec* ss,
    const void* map, const PaBufferAttr* attr, int* error);
using PaSimpleWriteFn = int (*)(void* s, const void* data, size_t bytes, int* error);
using PaSimpleDrainFn = int (*)(void* s, int* error);
using PaSimpleFreeFn = void (*)(void* s);

inline double pseudo_noise(size_t i, uint32_t seed) {
    uint32_t h = static_cast<uint32_t>(i) * 747796405u + seed;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return static_cast<double>(h & 0xFFFFu) / 32768.0 - 1.0;
}

inline uint32_t pack_cue_event(uint8_t cue, float vol, float pitch) {
    const uint32_t vq = static_cast<uint32_t>(std::clamp(vol, 0.0f, 1.5f) * (255.0f / 1.5f) + 0.5f);
    const uint32_t pq = static_cast<uint32_t>(std::clamp(pitch, 0.5f, 2.0f) * (255.0f / 2.0f) + 0.5f);
    return static_cast<uint32_t>(cue) | (vq << 8u) | (pq << 16u);
}

inline void unpack_cue_event(uint32_t packed, uint8_t& cue, float& vol, float& pitch) {
    cue = static_cast<uint8_t>(packed & 0xFFu);
    vol = static_cast<float>((packed >> 8u) & 0xFFu) * (1.5f / 255.0f);
    pitch = static_cast<float>((packed >> 16u) & 0xFFu) * (2.0f / 255.0f);
    if (pitch < 0.25f) pitch = 1.0f;
}

}  // namespace

std::vector<int16_t> generate_cue_pcm(SoundCue cue) {
    double duration_s = 0.045;
    switch (cue) {
        case SoundCue::Hit:        duration_s = 0.045; break;
        case SoundCue::Crit:       duration_s = 0.055; break;
        case SoundCue::Hurt:       duration_s = 0.050; break;
        case SoundCue::Block:      duration_s = 0.030; break;
        case SoundCue::StepGrass:  duration_s = 0.065; break;
        case SoundCue::StepStone:  duration_s = 0.048; break;
        case SoundCue::StepWood:   duration_s = 0.058; break;
        case SoundCue::StepSand:   duration_s = 0.072; break;
        case SoundCue::StepWater:
        case SoundCue::Splash:     duration_s = 0.088; break;
        case SoundCue::SwordSwing: duration_s = 0.085; break;
        case SoundCue::MenuClick:  duration_s = 0.022; break;
        case SoundCue::Anvil:      duration_s = 0.140; break;
        case SoundCue::Portal:     duration_s = 0.180; break;
        case SoundCue::Fire:       duration_s = 0.110; break;
        case SoundCue::Teleport:   duration_s = 0.110; break;
        default:                   duration_s = 0.045; break;
    }

    const size_t active_n = static_cast<size_t>(duration_s * static_cast<double>(kSrcRate));
    constexpr size_t kPadZero = 256;
    std::vector<int16_t> out(active_n + kPadZero, 0);

    double lp = 0.0;
    for (size_t i = 0; i < active_n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSrcRate);
        const double u = static_cast<double>(i) / static_cast<double>(active_n);
        const double env = std::pow(1.0 - u, 1.8) * std::min(1.0, t / 0.002);
        double sig = 0.0;
        switch (cue) {
            case SoundCue::Hit: {
                const double f = 680.0 - 320.0 * u;
                sig = (0.65 * std::sin(kTwoPi * f * t) + 0.35 * std::sin(kTwoPi * 1120.0 * t)) * env * 0.45;
                break;
            }
            case SoundCue::Crit: {
                const double f1 = 920.0 + 380.0 * (1.0 - u);
                sig = (0.55 * std::sin(kTwoPi * f1 * t) + 0.45 * std::sin(kTwoPi * 1480.0 * t)) * env * 0.50;
                break;
            }
            case SoundCue::Hurt: {
                const double f = 210.0 - 110.0 * u;
                sig = (0.75 * std::sin(kTwoPi * f * t) + 0.25 * std::sin(kTwoPi * 95.0 * t)) * env * 0.50;
                break;
            }
            case SoundCue::Block: {
                const double f = 440.0 + 180.0 * (1.0 - u);
                sig = std::sin(kTwoPi * f * t) * env * 0.38;
                break;
            }
            case SoundCue::StepGrass: {
                lp = lp * 0.80 + pseudo_noise(i, 101u) * 0.20;
                sig = lp * env * 0.22;
                break;
            }
            case SoundCue::StepStone: {
                lp = lp * 0.45 + pseudo_noise(i, 202u) * 0.55;
                sig = (lp * 0.6 + std::sin(kTwoPi * (260.0 - 110.0 * u) * t) * 0.4) * env * 0.24;
                break;
            }
            case SoundCue::StepWood: {
                const double f = 195.0 - 55.0 * u;
                sig = (std::sin(kTwoPi * f * t) * 0.75 + pseudo_noise(i, 303u) * 0.25) * env * 0.24;
                break;
            }
            case SoundCue::StepSand: {
                lp = lp * 0.65 + pseudo_noise(i, 404u) * 0.35;
                sig = lp * std::sin(u * 3.14159265) * 0.20;
                break;
            }
            case SoundCue::StepWater:
            case SoundCue::Splash: {
                lp = lp * 0.72 + pseudo_noise(i, 505u) * 0.28;
                const double bubble = std::sin(kTwoPi * (420.0 + 260.0 * u) * t) * 0.28;
                sig = (lp * 0.72 + bubble) * env * 0.28;
                break;
            }
            case SoundCue::SwordSwing: {
                lp = lp * (0.86 - 0.35 * u) + pseudo_noise(i, 606u) * (0.14 + 0.35 * u);
                sig = lp * std::sin(u * 3.14159265) * 0.34;
                break;
            }
            case SoundCue::MenuClick: {
                sig = std::sin(kTwoPi * (1180.0 - 240.0 * u) * t) * env * 0.28;
                break;
            }
            case SoundCue::Anvil: {
                sig = (std::sin(kTwoPi * 720.0 * t) * 0.6 + std::sin(kTwoPi * 1190.0 * t) * 0.4) * env * 0.42;
                break;
            }
            case SoundCue::Portal: {
                sig = (std::sin(kTwoPi * (180.0 + 120.0 * u) * t) * 0.5 + pseudo_noise(i, 707u) * 0.25) * env * 0.26;
                break;
            }
            case SoundCue::Fire: {
                lp = lp * 0.78 + pseudo_noise(i, 808u) * 0.22;
                sig = lp * env * 0.26;
                break;
            }
            case SoundCue::Teleport: {
                sig = std::sin(kTwoPi * (520.0 - 300.0 * u) * t) * env * 0.36;
                break;
            }
            default: {
                sig = std::sin(kTwoPi * (440.0 + 180.0 * (1.0 - u)) * t) * env * 0.25;
                break;
            }
        }
        out[i] = static_cast<int16_t>(std::clamp(sig * 32767.0, -32767.0, 32767.0));
    }
    return out;
}

bool map_mc189_sound_name(std::string_view name, SoundCue& out_cue) {
    if (name.rfind("minecraft:", 0) == 0) {
        name.remove_prefix(10);
    }
    if (name == "dig.wood" || name == "block.wood.break" || name == "block.wood.place") { out_cue = SoundCue::Block; return true; }
    if (name == "dig.grass" || name == "block.grass.break" || name == "block.grass.place") { out_cue = SoundCue::DigGrass; return true; }
    if (name == "dig.stone" || name == "block.stone.break" || name == "block.stone.place") { out_cue = SoundCue::DigStone; return true; }
    if (name == "dig.sand" || name == "block.sand.break" || name == "block.sand.place") { out_cue = SoundCue::DigSand; return true; }
    if (name == "dig.gravel" || name == "block.gravel.break" || name == "block.gravel.place") { out_cue = SoundCue::DigGravel; return true; }
    if (name == "dig.glass" || name == "random.glass" || name == "block.glass.break") { out_cue = SoundCue::DigGlass; return true; }
    if (name == "dig.snow" || name == "block.snow.break") { out_cue = SoundCue::DigSnow; return true; }
    if (name == "dig.cloth" || name == "block.wool.break") { out_cue = SoundCue::DigCloth; return true; }
    if (name == "step.grass" || name == "step.snow" || name == "block.grass.step") { out_cue = SoundCue::StepGrass; return true; }
    if (name == "step.stone" || name == "step.ladder" || name == "block.stone.step") { out_cue = SoundCue::StepStone; return true; }
    if (name == "step.wood" || name == "step.cloth" || name == "block.wood.step") { out_cue = SoundCue::StepWood; return true; }
    if (name == "step.sand" || name == "step.gravel" || name == "block.sand.step") { out_cue = SoundCue::StepSand; return true; }
    if (name == "liquid.splash" || name == "random.splash" || name == "game.player.swim.splash" ||
        name == "entity.player.splash") { out_cue = SoundCue::Splash; return true; }
    if (name == "liquid.swim" || name == "game.player.swim" || name == "entity.player.swim") {
        out_cue = SoundCue::StepWater;
        return true;
    }
    if (name == "game.player.hurt" || name == "game.neutral.hurt" || name == "game.hostile.hurt" ||
        name == "game.player.hurt.fall.small" || name == "game.player.hurt.fall.big" ||
        name == "entity.player.hurt" ||
        (name.rfind("mob.", 0) == 0 && name.find(".hurt") != std::string_view::npos)) {
        out_cue = SoundCue::Hurt;
        return true;
    }
    if (name == "damage.hit" || name == "entity.player.attack.strong" || name == "entity.player.attack.weak") {
        out_cue = SoundCue::Hit;
        return true;
    }
    if (name == "random.bow" || name == "entity.arrow.shoot") { out_cue = SoundCue::Bow; return true; }
    if (name == "random.bowhit" || name == "random.successful_hit" || name == "entity.arrow.hit_player") {
        out_cue = SoundCue::BowHit;
        return true;
    }
    if (name == "random.pop" || name == "entity.item.pickup") { out_cue = SoundCue::Pop; return true; }
    if (name == "random.orb" || name == "entity.experience_orb.pickup") { out_cue = SoundCue::Orb; return true; }
    if (name == "random.levelup" || name == "entity.player.levelup") { out_cue = SoundCue::LevelUp; return true; }
    if (name == "random.eat" || name == "random.burp" || name == "random.drink" || name == "entity.generic.eat") {
        out_cue = SoundCue::Eat;
        return true;
    }
    if (name == "random.explode" || name == "entity.generic.explode") { out_cue = SoundCue::Explode; return true; }
    if (name == "random.chestopen" || name == "block.chest.open") { out_cue = SoundCue::ChestOpen; return true; }
    if (name == "random.chestclosed" || name == "block.chest.close") { out_cue = SoundCue::ChestClose; return true; }
    if (name == "random.door_open" || name == "block.wooden_door.open") { out_cue = SoundCue::DoorOpen; return true; }
    if (name == "random.door_close" || name == "block.wooden_door.close") { out_cue = SoundCue::DoorClose; return true; }
    if (name == "random.click" || name == "random.wood_click" || name == "gui.button.press" ||
        name == "ui.button.click" || name == "block.stone_button.click_on") {
        out_cue = SoundCue::MenuClick;
        return true;
    }
    if (name == "note.pling" || name == "block.note_block.pling") { out_cue = SoundCue::NotePling; return true; }
    if (name.rfind("note.", 0) == 0 || name.rfind("block.note_block.", 0) == 0) {
        out_cue = SoundCue::NoteHarp;
        return true;
    }
    if (name == "random.fizz" || name == "fire.ignite" || name == "item.flintandsteel.use") {
        out_cue = SoundCue::Fizz;
        return true;
    }
    if (name == "fire.fire" || name == "block.fire.ambient") { out_cue = SoundCue::Fire; return true; }
    if (name == "random.break" || name == "entity.item.break") { out_cue = SoundCue::BreakTool; return true; }
    if (name.rfind("random.anvil_", 0) == 0 || name.rfind("block.anvil.", 0) == 0) {
        out_cue = SoundCue::Anvil;
        return true;
    }
    if (name.rfind("portal.", 0) == 0 || name.rfind("block.portal.", 0) == 0) {
        out_cue = SoundCue::Portal;
        return true;
    }
    if (name == "mob.endermen.portal" || name == "entity.enderman.teleport") {
        out_cue = SoundCue::Teleport;
        return true;
    }
    return false;
}

SoundCue dig_cue_for_block(uint16_t block_id) {
    switch (block_id) {
        case 2: case 3: case 6: case 18: case 31: case 32: case 37: case 38:
        case 39: case 40: case 59: case 60: case 81: case 83: case 86: case 91:
        case 103: case 104: case 105: case 106: case 110: case 111: case 115:
        case 141: case 142: case 161: case 170: case 175:
            return SoundCue::DigGrass;
        case 12: case 88:
            return SoundCue::DigSand;
        case 13:
            return SoundCue::DigGravel;
        case 20: case 79: case 89: case 95: case 102: case 138: case 160: case 169: case 174:
            return SoundCue::DigGlass;
        case 78: case 80:
            return SoundCue::DigSnow;
        case 35: case 171:
            return SoundCue::DigCloth;
        case 5: case 17: case 25: case 26: case 47: case 53: case 54: case 58:
        case 63: case 64: case 65: case 68: case 72: case 84: case 85: case 96:
        case 99: case 100: case 107: case 125: case 126: case 134: case 135: case 136:
        case 143: case 146: case 162: case 163: case 164: case 176: case 177:
        case 183: case 184: case 185: case 186: case 187: case 188: case 189:
        case 190: case 191: case 192: case 193: case 194: case 195: case 196: case 197:
            return SoundCue::Block;
        default:
            return SoundCue::DigStone;
    }
}

SoundCueEngine::~SoundCueEngine() {
    destroy();
}

bool SoundCueEngine::init(bool enabled) {
    destroy();
    if (!enabled) return false;

    for (uint64_t& t : last_cue_ns_) t = 0u;
    cave_reverb_.store(0.0f, std::memory_order_release);
    underwater_.store(false, std::memory_order_release);
    amb_rain_.store(0.0f, std::memory_order_release);
    amb_wind_.store(0.0f, std::memory_order_release);
    amb_water_.store(0.0f, std::memory_order_release);
    amb_cave_.store(0.0f, std::memory_order_release);
    amb_horror_.store(false, std::memory_order_release);
    stop_.store(false, std::memory_order_release);
    write_idx_.store(0, std::memory_order_release);
    read_idx_.store(0, std::memory_order_release);
    ready_.store(false, std::memory_order_release);
    worker_ = std::thread(&SoundCueEngine::worker_loop, this);
    return true;
}

void SoundCueEngine::destroy() {
    stop_.store(true, std::memory_order_release);
    ready_.store(false, std::memory_order_release);
    wake_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void SoundCueEngine::set_master_volume(float vol_01) {
    master_volume_.store(std::clamp(vol_01, 0.0f, 1.0f), std::memory_order_release);
}

bool SoundCueEngine::is_ui_cue(SoundCue cue) {
    switch (cue) {
        case SoundCue::MenuClick:
        case SoundCue::Pop:
        case SoundCue::Orb:
        case SoundCue::LevelUp:
        case SoundCue::NotePling:
        case SoundCue::NoteHarp:
            return true;
        default:
            return false;
    }
}

void SoundCueEngine::set_cave_reverb(float amount) {
    cave_reverb_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_release);
}

void SoundCueEngine::set_underwater(bool uw) {
    underwater_.store(uw, std::memory_order_release);
}

void SoundCueEngine::set_ambience(float rain, float wind, float water_near, float cave_depth, bool horror_mode) {
    amb_rain_.store(std::clamp(rain, 0.0f, 1.0f), std::memory_order_release);
    amb_wind_.store(std::clamp(wind, 0.0f, 1.0f), std::memory_order_release);
    amb_water_.store(std::clamp(water_near, 0.0f, 1.0f), std::memory_order_release);
    amb_cave_.store(std::clamp(cave_depth, 0.0f, 1.0f), std::memory_order_release);
    amb_horror_.store(horror_mode, std::memory_order_release);
}

void SoundCueEngine::play(SoundCue cue, float volume, float pitch) {
    if (!ready_.load(std::memory_order_acquire)) return;
    const uint8_t ci = std::min<uint8_t>(static_cast<uint8_t>(cue), static_cast<uint8_t>(kNumCues - 1u));
    const uint64_t now = now_ns();
    const uint64_t cooldown_ns = (ci >= 4u && ci <= 8u) ? 160000000ULL : 18000000ULL;
    if (last_cue_ns_[ci] != 0u && now >= last_cue_ns_[ci] && (now - last_cue_ns_[ci]) < cooldown_ns) {
        return;
    }
    const uint32_t w = write_idx_.load(std::memory_order_relaxed);
    const uint32_t r = read_idx_.load(std::memory_order_acquire);
    if (w - r >= kRingSize) return;
    last_cue_ns_[ci] = now;
    ring_[w % kRingSize].store(pack_cue_event(ci, volume, pitch), std::memory_order_relaxed);
    write_idx_.store(w + 1u, std::memory_order_release);
    wake_cv_.notify_one();
}

void SoundCueEngine::worker_loop() {
    uint32_t vanilla_clips = 0;
    if (const char* home = std::getenv("HOME")) {
        const std::string path = std::string(home) + "/.cache/slippersteve2/vanilla_sounds.bin";
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            struct Header { char magic[4]; uint32_t version; uint32_t rate; uint32_t num_cues; uint32_t num_entries; } hdr{};
            if (std::fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
                std::memcmp(hdr.magic, "SS2A", 4) == 0 && hdr.version == 1u &&
                hdr.rate == kSrcRate && hdr.num_entries > 0u && hdr.num_entries <= 512u) {
                for (uint32_t i = 0; i < hdr.num_entries; ++i) {
                    uint32_t cue_idx = 0, n_samples = 0;
                    if (std::fread(&cue_idx, 1, 4, f) != 4 || std::fread(&n_samples, 1, 4, f) != 4) break;
                    if (n_samples > kSrcRate * 4u) break;
                    std::vector<int16_t> clip(n_samples);
                    if (std::fread(clip.data(), sizeof(int16_t), n_samples, f) != n_samples) break;
                    if (cue_idx < kNumCues && !clip.empty()) {
                        variants_[cue_idx].push_back(std::move(clip));
                        ++vanilla_clips;
                    }
                }
            }
            std::fclose(f);
        }
    }
    for (uint32_t i = 0; i < kNumCues; ++i) {
        variant_rr_[i] = 0u;
        if (variants_[i].empty()) {
            pcm_[i] = generate_cue_pcm(static_cast<SoundCue>(i));
        }
    }

    if (stop_.load(std::memory_order_acquire)) return;

    void* lib = dlopen("libpulse-simple.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "[audio] WARNING: libpulse-simple.so.0 unavailable\n");
        ready_.store(false, std::memory_order_release);
        return;
    }
    auto fn_new = reinterpret_cast<PaSimpleNewFn>(dlsym(lib, "pa_simple_new"));
    auto fn_write = reinterpret_cast<PaSimpleWriteFn>(dlsym(lib, "pa_simple_write"));
    auto fn_drain = reinterpret_cast<PaSimpleDrainFn>(dlsym(lib, "pa_simple_drain"));
    auto fn_free = reinterpret_cast<PaSimpleFreeFn>(dlsym(lib, "pa_simple_free"));
    if (!fn_new || !fn_write || !fn_free) {
        std::fprintf(stderr, "[audio] WARNING: missing pa_simple symbols\n");
        dlclose(lib);
        ready_.store(false, std::memory_order_release);
        return;
    }

    // Native PipeWire rate & channel layout (48 kHz stereo S16LE) with prebuf=0 so short clicks play immediately!
    const PaSampleSpec spec{3, kOutRate, 2};
    const PaBufferAttr attr{32768u, 7680u, 0u, 1920u, ~0u};
    int err = 0;
    void* pa = fn_new(nullptr, "SlipperSteve2", 1, nullptr, "Game Audio", &spec, nullptr, &attr, &err);
    if (!pa) {
        std::fprintf(stderr, "[audio] WARNING: pa_simple_new failed (err=%d)\n", err);
        dlclose(lib);
        ready_.store(false, std::memory_order_release);
        return;
    }
    ready_.store(true, std::memory_order_release);
    std::printf("[audio] PulseAudio/PipeWire stream ready (%uHz stereo, %u vanilla variants)\n",
                kOutRate, vanilla_clips);

    struct Voice {
        const std::vector<int16_t>* clip = nullptr;
        double pos = 0.0;
        double step = static_cast<double>(kSrcRate) / static_cast<double>(kOutRate);
        float gain = 1.0f;
        uint64_t seq = 0;
        bool active = false;
        bool is_ui = false;
    };
    constexpr size_t kMaxVoices = 16;
    std::array<Voice, kMaxVoices> voices{};
    uint64_t voice_seq = 0;
    uint32_t pitch_rng = 0x9E3779B9u;

    // Warm low-pass-damped 2-tap prime diffuse cave tail (zero metallic comb ring!) + underwater 500 Hz single-pole LPF
    constexpr size_t kTap1 = 1381;  // ~28.8 ms @ 48 kHz
    constexpr size_t kTap2 = 2063;  // ~43.0 ms @ 48 kHz
    std::vector<float> comb1(kTap1, 0.0f);
    std::vector<float> comb2(kTap2, 0.0f);
    size_t c1_idx = 0, c2_idx = 0;
    float comb_lp1 = 0.0f, comb_lp2 = 0.0f;
    float lp_state = 0.0f;
    float amb_rain_lp = 0.0f, amb_wind_lp = 0.0f, amb_water_lp = 0.0f;
    uint32_t amb_rng = 0x51F0D32Bu;
    double amb_phase = 0.0;
    uint64_t horror_next_samples = kOutRate * 20u;
    uint64_t horror_sample_clock = 0u;
    float horror_stinger_env = 0.0f;
    double horror_stinger_phase = 0.0;

    std::array<int16_t, kMixFrames * 2> out_block{};
    const std::array<int16_t, kMixFrames * 2> silence_block{};
    bool was_idle = true;
    int tail_blocks_left = 0;

    auto drain_incoming = [&]() {
        uint32_t r = read_idx_.load(std::memory_order_relaxed);
        const uint32_t w = write_idx_.load(std::memory_order_acquire);
        while (r != w) {
            uint8_t idx = 0;
            float vol = 1.0f, pitch = 1.0f;
            unpack_cue_event(ring_[r % kRingSize].load(std::memory_order_relaxed), idx, vol, pitch);
            r += 1u;
            idx = std::min<uint8_t>(idx, static_cast<uint8_t>(kNumCues - 1u));
            const auto& vlist = variants_[idx];
            const std::vector<int16_t>* clip = !vlist.empty()
                ? &vlist[(variant_rr_[idx]++) % vlist.size()]
                : &pcm_[idx];
            if (!clip->empty()) {
                // Subtle vanilla pitch jitter for footsteps/dig/hits when caller passes default pitch=1.0
                if (std::fabs(pitch - 1.0f) < 0.01f && idx != static_cast<uint8_t>(SoundCue::MenuClick) &&
                    idx != static_cast<uint8_t>(SoundCue::NotePling) && idx != static_cast<uint8_t>(SoundCue::NoteHarp)) {
                    pitch_rng = pitch_rng * 1664525u + 1013904223u;
                    const float jitter = (static_cast<float>(pitch_rng >> 16u) / 65535.0f - 0.5f) * 0.10f;
                    pitch = std::clamp(1.0f + jitter, 0.92f, 1.08f);
                }
                size_t slot = 0;
                uint64_t oldest = ~0ULL;
                for (size_t i = 0; i < kMaxVoices; ++i) {
                    if (!voices[i].active) { slot = i; break; }
                    if (voices[i].seq < oldest) { oldest = voices[i].seq; slot = i; }
                }
                voices[slot].clip = clip;
                voices[slot].pos = 0.0;
                voices[slot].step = (static_cast<double>(kSrcRate) / static_cast<double>(kOutRate)) * static_cast<double>(pitch);
                voices[slot].gain = std::clamp(vol, 0.05f, 1.25f);
                voices[slot].seq = ++voice_seq;
                voices[slot].active = true;
                voices[slot].is_ui = is_ui_cue(static_cast<SoundCue>(idx));
                tail_blocks_left = 30;  // 300 ms silent tail after last active sample
            }
        }
        read_idx_.store(r, std::memory_order_release);
    };

    while (!stop_.load(std::memory_order_acquire)) {
        drain_incoming();

        bool any_active = false;
        for (const Voice& v : voices) {
            if (v.active) { any_active = true; break; }
        }
        const float a_rain = amb_rain_.load(std::memory_order_relaxed);
        const float a_wind = amb_wind_.load(std::memory_order_relaxed);
        const float a_water = amb_water_.load(std::memory_order_relaxed);
        const float a_cave = amb_cave_.load(std::memory_order_relaxed);
        const bool a_horror = amb_horror_.load(std::memory_order_relaxed);
        const bool amb_active = (a_rain > 0.02f || a_wind > 0.02f || a_water > 0.02f || a_cave > 0.02f || a_horror);

        if (!any_active && !amb_active && tail_blocks_left <= 0) {
            if (!was_idle) {
                if (fn_drain) fn_drain(pa, &err);
                was_idle = true;
            }
            std::unique_lock<std::mutex> lk(wake_mu_);
            wake_cv_.wait_for(lk, std::chrono::milliseconds(5));
            continue;
        }

        // Wake lead-in so suspended PipeWire filter-chain sinks open cleanly before the first transient
        if (was_idle) {
            was_idle = false;
            fn_write(pa, silence_block.data(), silence_block.size() * sizeof(int16_t), &err);
            fn_write(pa, silence_block.data(), silence_block.size() * sizeof(int16_t), &err);
        }

        const float master_vol = master_volume_.load(std::memory_order_relaxed);
        const float rev = cave_reverb_.load(std::memory_order_relaxed);
        const bool uw = underwater_.load(std::memory_order_relaxed);
        constexpr float kUwAlpha = 0.064f;  // ~500 Hz single-pole low-pass at 48 kHz

        for (size_t f = 0; f < kMixFrames; ++f) {
            float world_mix = 0.0f;
            float ui_mix = 0.0f;
            for (Voice& v : voices) {
                if (!v.active || !v.clip) continue;
                const size_t n = v.clip->size();
                const size_t i0 = static_cast<size_t>(v.pos);
                if (i0 >= n) {
                    v.active = false;
                    continue;
                }
                const float frac = static_cast<float>(v.pos - static_cast<double>(i0));
                const float s0 = static_cast<float>((*v.clip)[i0]);
                const float s1 = (i0 + 1u < n) ? static_cast<float>((*v.clip)[i0 + 1u]) : s0;
                const float val = (s0 + (s1 - s0) * frac) * v.gain;
                if (v.is_ui) ui_mix += val;
                else world_mix += val;
                v.pos += v.step;
                if (v.pos >= static_cast<double>(n)) v.active = false;
            }

            if (amb_active) {
                amb_rng = amb_rng * 1664525u + 1013904223u;
                const float wn = static_cast<float>(static_cast<int32_t>(amb_rng) >> 16) * (1.0f / 32768.0f);
                amb_rain_lp += 0.24f * (wn - amb_rain_lp);
                amb_wind_lp += 0.044f * (wn - amb_wind_lp);
                amb_water_lp += 0.11f * (wn - amb_water_lp);
                amb_phase += kTwoPi / static_cast<double>(kOutRate);
                const float wind_mod = 0.55f + 0.45f * static_cast<float>(std::sin(amb_phase * 0.15));
                const float duck = a_horror ? 0.55f : 1.0f;
                float bed = (amb_rain_lp * a_rain * 0.050f +
                             amb_wind_lp * a_wind * wind_mod * 0.040f +
                             amb_water_lp * a_water * 0.042f +
                             static_cast<float>(std::sin(amb_phase * 92.0)) * a_cave * 0.018f) * duck;
                if (a_horror) {
                    if (++horror_sample_clock >= horror_next_samples) {
                        horror_sample_clock = 0u;
                        horror_next_samples = static_cast<uint64_t>(kOutRate) * (18u + (amb_rng & 7u));
                        horror_stinger_env = 0.036f;
                    }
                    if (horror_stinger_env > 0.0001f) {
                        horror_stinger_phase += kTwoPi * 233.08 / static_cast<double>(kOutRate);
                        bed += static_cast<float>(std::sin(horror_stinger_phase)) * horror_stinger_env;
                        horror_stinger_env *= 0.99993f;
                    }
                }
                world_mix += std::clamp(bed, -0.08f, 0.08f) * 32767.0f;
            }
            float sample;
            if (rev > 0.01f) {
                const float d1 = comb1[c1_idx];
                const float d2 = comb2[c2_idx];
                comb_lp1 = comb_lp1 * 0.68f + d1 * 0.32f;
                comb_lp2 = comb_lp2 * 0.68f + d2 * 0.32f;
                const float fb = std::min(0.22f, 0.08f + 0.14f * rev);
                comb1[c1_idx] = world_mix + comb_lp2 * fb;
                comb2[c2_idx] = world_mix * 0.85f + comb_lp1 * fb;
                if (++c1_idx >= kTap1) c1_idx = 0;
                if (++c2_idx >= kTap2) c2_idx = 0;
                const float wet = std::min(0.14f, rev * 0.14f);
                sample = world_mix + (comb_lp1 + comb_lp2) * (0.5f * wet) + ui_mix;
            } else {
                comb1[c1_idx] = 0.0f;
                comb2[c2_idx] = 0.0f;
                if (++c1_idx >= kTap1) c1_idx = 0;
                if (++c2_idx >= kTap2) c2_idx = 0;
                comb_lp1 *= 0.995f;
                comb_lp2 *= 0.995f;
                sample = world_mix + ui_mix;
            }
            if (uw) {
                lp_state += kUwAlpha * (sample - lp_state);
                sample = lp_state * 0.90f;
            } else {
                lp_state = sample;
            }

            // Master volume scaling BEFORE soft limiter to prevent harsh clipping
            sample *= master_vol;
            const float norm = std::clamp(sample * (1.0f / 32767.0f), -2.5f, 2.5f);
            const float limited = (std::fabs(norm) <= 0.85f) ? norm : std::tanh(norm);
            const int16_t s16 = static_cast<int16_t>(std::clamp(limited * 32767.0f, -32767.0f, 32767.0f));
            out_block[f * 2u + 0u] = s16;
            out_block[f * 2u + 1u] = s16;
        }

        if (!any_active && tail_blocks_left > 0) --tail_blocks_left;
        fn_write(pa, out_block.data(), out_block.size() * sizeof(int16_t), &err);
    }

    if (!was_idle && fn_drain) fn_drain(pa, &err);
    fn_free(pa);
    dlclose(lib);
}

}  // namespace ss
