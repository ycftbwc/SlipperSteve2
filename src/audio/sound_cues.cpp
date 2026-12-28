#include "audio/sound_cues.hpp"
#include "core/clock.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

namespace ss {

namespace {

constexpr uint32_t kSampleRate = 44100;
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
using PaSimpleFreeFn = void (*)(void* s);

inline double pseudo_noise(size_t i, uint32_t seed) {
    uint32_t h = static_cast<uint32_t>(i) * 747796405u + seed;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return static_cast<double>(h & 0xFFFFu) / 32768.0 - 1.0;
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
        case SoundCue::StepWater:  duration_s = 0.088; break;
        case SoundCue::SwordSwing: duration_s = 0.085; break;
        case SoundCue::MenuClick:  duration_s = 0.022; break;
        default:                   duration_s = 0.045; break;
    }

    const size_t active_n = static_cast<size_t>(duration_s * static_cast<double>(kSampleRate));
    constexpr size_t kPadZero = 256;
    std::vector<int16_t> out(active_n + kPadZero, 0);

    double lp = 0.0;
    for (size_t i = 0; i < active_n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSampleRate);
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
                const double f2 = 1480.0;
                sig = (0.55 * std::sin(kTwoPi * f1 * t) + 0.45 * std::sin(kTwoPi * f2 * t)) * env * 0.50;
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
                const double n = pseudo_noise(i, 202u);
                lp = lp * 0.45 + n * 0.55;
                sig = (lp * 0.6 + std::sin(kTwoPi * (260.0 - 110.0 * u) * t) * 0.4) * env * 0.24;
                break;
            }
            case SoundCue::StepWood: {
                const double f = 195.0 - 55.0 * u;
                sig = (std::sin(kTwoPi * f * t) * 0.75 + pseudo_noise(i, 303u) * 0.25) * env * 0.24;
                break;
            }
            case SoundCue::StepSand: {
                const double n = pseudo_noise(i, 404u);
                lp = lp * 0.65 + n * 0.35;
                sig = lp * std::sin(u * 3.14159265) * 0.20;
                break;
            }
            case SoundCue::StepWater: {
                lp = lp * 0.72 + pseudo_noise(i, 505u) * 0.28;
                const double bubble = std::sin(kTwoPi * (420.0 + 260.0 * u) * t) * 0.28;
                sig = (lp * 0.72 + bubble) * env * 0.28;
                break;
            }
            case SoundCue::SwordSwing: {
                const double n = pseudo_noise(i, 606u);
                lp = lp * (0.86 - 0.35 * u) + n * (0.14 + 0.35 * u);
                sig = lp * std::sin(u * 3.14159265) * 0.34;
                break;
            }
            case SoundCue::MenuClick: {
                const double f = 1180.0 - 240.0 * u;
                sig = std::sin(kTwoPi * f * t) * env * 0.28;
                break;
            }
            default: {
                const double f = 440.0 + 180.0 * (1.0 - u);
                sig = std::sin(kTwoPi * f * t) * env * 0.25;
                break;
            }
        }
        const int s = static_cast<int>(std::clamp(sig * 32767.0, -32767.0, 32767.0));
        out[i] = static_cast<int16_t>(s);
    }
    return out;
}

bool map_mc189_sound_name(std::string_view name, SoundCue& out_cue) {
    if (name == "dig.wood") { out_cue = SoundCue::Block; return true; }
    if (name == "dig.grass") { out_cue = SoundCue::DigGrass; return true; }
    if (name == "dig.stone") { out_cue = SoundCue::DigStone; return true; }
    if (name == "dig.sand") { out_cue = SoundCue::DigSand; return true; }
    if (name == "dig.gravel") { out_cue = SoundCue::DigGravel; return true; }
    if (name == "dig.glass" || name == "random.glass") { out_cue = SoundCue::DigGlass; return true; }
    if (name == "dig.snow") { out_cue = SoundCue::DigSnow; return true; }
    if (name == "dig.cloth") { out_cue = SoundCue::DigCloth; return true; }
    if (name == "step.grass" || name == "step.snow") { out_cue = SoundCue::StepGrass; return true; }
    if (name == "step.stone" || name == "step.ladder") { out_cue = SoundCue::StepStone; return true; }
    if (name == "step.wood" || name == "step.cloth") { out_cue = SoundCue::StepWood; return true; }
    if (name == "step.sand" || name == "step.gravel") { out_cue = SoundCue::StepSand; return true; }
    if (name == "liquid.splash" || name == "liquid.swim" || name == "game.player.swim" ||
        name == "game.player.swim.splash" || name == "random.splash") { out_cue = SoundCue::StepWater; return true; }
    if (name == "game.player.hurt" || name == "game.neutral.hurt" || name == "game.hostile.hurt" ||
        name == "game.player.hurt.fall.small" || name == "game.player.hurt.fall.big" ||
        (name.rfind("mob.", 0) == 0 && name.find(".hurt") != std::string_view::npos)) {
        out_cue = SoundCue::Hurt;
        return true;
    }
    if (name == "damage.hit") { out_cue = SoundCue::Hit; return true; }
    if (name == "random.bow") { out_cue = SoundCue::Bow; return true; }
    if (name == "random.bowhit" || name == "random.successful_hit") { out_cue = SoundCue::BowHit; return true; }
    if (name == "random.pop") { out_cue = SoundCue::Pop; return true; }
    if (name == "random.orb") { out_cue = SoundCue::Orb; return true; }
    if (name == "random.levelup") { out_cue = SoundCue::LevelUp; return true; }
    if (name == "random.eat" || name == "random.burp" || name == "random.drink") { out_cue = SoundCue::Eat; return true; }
    if (name == "random.explode") { out_cue = SoundCue::Explode; return true; }
    if (name == "random.chestopen") { out_cue = SoundCue::ChestOpen; return true; }
    if (name == "random.chestclosed") { out_cue = SoundCue::ChestClose; return true; }
    if (name == "random.door_open") { out_cue = SoundCue::DoorOpen; return true; }
    if (name == "random.door_close") { out_cue = SoundCue::DoorClose; return true; }
    if (name == "random.click" || name == "random.wood_click" || name == "gui.button.press") {
        out_cue = SoundCue::MenuClick;
        return true;
    }
    if (name == "note.pling") { out_cue = SoundCue::NotePling; return true; }
    if (name == "note.harp" || name == "note.bass" || name == "note.bassattack" || name == "note.bd" ||
        name == "note.hat" || name == "note.snare") { out_cue = SoundCue::NoteHarp; return true; }
    if (name == "random.fizz" || name == "fire.ignite") { out_cue = SoundCue::Fizz; return true; }
    if (name == "random.break") { out_cue = SoundCue::BreakTool; return true; }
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

void SoundCueEngine::set_cave_reverb(float amount) {
    cave_reverb_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_release);
}

void SoundCueEngine::play(SoundCue cue) {
    if (!ready_.load(std::memory_order_acquire)) return;
    const uint8_t ci = std::min<uint8_t>(static_cast<uint8_t>(cue), static_cast<uint8_t>(kNumCues - 1u));
    const uint64_t now = now_ns();
    const uint64_t cooldown_ns = (ci >= 4u && ci <= 8u) ? 180000000ULL : 25000000ULL;
    if (last_cue_ns_[ci] != 0u && now >= last_cue_ns_[ci] && (now - last_cue_ns_[ci]) < cooldown_ns) {
        return;
    }
    const uint32_t w = write_idx_.load(std::memory_order_relaxed);
    const uint32_t r = read_idx_.load(std::memory_order_acquire);
    if (w - r >= kRingSize) return;
    last_cue_ns_[ci] = now;
    ring_[w % kRingSize].store(ci, std::memory_order_relaxed);
    write_idx_.store(w + 1u, std::memory_order_release);
    if (wake_mu_.try_lock()) {
        wake_cv_.notify_one();
        wake_mu_.unlock();
    }
}

void SoundCueEngine::worker_loop() {
    bool loaded_vanilla = false;
    uint32_t vanilla_clips = 0;
    if (const char* home = std::getenv("HOME")) {
        const std::string path = std::string(home) + "/.cache/slippersteve2/vanilla_sounds.bin";
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            struct Header { char magic[4]; uint32_t version; uint32_t rate; uint32_t num_cues; uint32_t num_entries; } hdr{};
            if (std::fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
                std::memcmp(hdr.magic, "SS2A", 4) == 0 && hdr.version == 1u &&
                hdr.rate == kSampleRate && hdr.num_entries > 0u && hdr.num_entries <= 512u) {
                for (uint32_t i = 0; i < hdr.num_entries; ++i) {
                    uint32_t cue_idx = 0, n_samples = 0;
                    if (std::fread(&cue_idx, 1, 4, f) != 4 || std::fread(&n_samples, 1, 4, f) != 4) break;
                    if (n_samples > kSampleRate * 4u) break;
                    std::vector<int16_t> clip(n_samples);
                    if (std::fread(clip.data(), sizeof(int16_t), n_samples, f) != n_samples) break;
                    if (cue_idx < kNumCues && !clip.empty()) {
                        variants_[cue_idx].push_back(std::move(clip));
                        ++vanilla_clips;
                    }
                }
                loaded_vanilla = (vanilla_clips > 0u);
            }
            std::fclose(f);
        }
    }
    if (loaded_vanilla) {
        std::printf("[audio] Loaded %u vanilla Minecraft 1.8.9 sound variants\n", vanilla_clips);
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
        ready_.store(false, std::memory_order_release);
        return;
    }
    auto fn_new = reinterpret_cast<PaSimpleNewFn>(dlsym(lib, "pa_simple_new"));
    auto fn_write = reinterpret_cast<PaSimpleWriteFn>(dlsym(lib, "pa_simple_write"));
    auto fn_free = reinterpret_cast<PaSimpleFreeFn>(dlsym(lib, "pa_simple_free"));
    if (!fn_new || !fn_write || !fn_free) {
        dlclose(lib);
        ready_.store(false, std::memory_order_release);
        return;
    }

    const PaSampleSpec spec{3, kSampleRate, 1};
    const PaBufferAttr attr{4096u, 1764u, ~0u, 441u, ~0u};
    int err = 0;
    void* pa = fn_new(nullptr, "SlipperSteve2", 1, nullptr, "Audio", &spec, nullptr, &attr, &err);
    if (!pa) {
        dlclose(lib);
        ready_.store(false, std::memory_order_release);
        return;
    }
    ready_.store(true, std::memory_order_release);

    // Lightweight Schroeder comb reverb tail when deep underground
    std::vector<int16_t> wet_buf;
    constexpr size_t kCombDelay = 2866;  // ~65 ms cave wall reflection
    std::vector<float> comb(kCombDelay, 0.0f);
    size_t comb_pos = 0;

    while (!stop_.load(std::memory_order_acquire)) {
        const uint32_t r = read_idx_.load(std::memory_order_relaxed);
        const uint32_t w = write_idx_.load(std::memory_order_acquire);
        if (r != w) {
            const uint8_t idx = std::min<uint8_t>(ring_[r % kRingSize].load(std::memory_order_relaxed),
                                                  static_cast<uint8_t>(kNumCues - 1u));
            read_idx_.store(r + 1u, std::memory_order_release);
            const auto& vlist = variants_[idx];
            const std::vector<int16_t>& buf = !vlist.empty()
                ? vlist[(variant_rr_[idx]++) % vlist.size()]
                : pcm_[idx];
            if (!buf.empty()) {
                const float rev = cave_reverb_.load(std::memory_order_relaxed);
                if (rev > 0.05f) {
                    wet_buf.resize(buf.size() + 3000u);
                    const float fb = 0.25f + 0.30f * rev;
                    for (size_t i = 0; i < wet_buf.size(); ++i) {
                        const float dry = (i < buf.size()) ? static_cast<float>(buf[i]) : 0.0f;
                        const float tap = comb[comb_pos];
                        comb[comb_pos] = dry + tap * fb;
                        if (++comb_pos >= kCombDelay) comb_pos = 0;
                        const float mix = dry + tap * (rev * 0.42f);
                        wet_buf[i] = static_cast<int16_t>(std::clamp(mix, -32767.0f, 32767.0f));
                    }
                    fn_write(pa, wet_buf.data(), wet_buf.size() * sizeof(int16_t), &err);
                } else {
                    fn_write(pa, buf.data(), buf.size() * sizeof(int16_t), &err);
                }
            }
            continue;
        }
        std::unique_lock<std::mutex> lk(wake_mu_);
        wake_cv_.wait_for(lk, std::chrono::milliseconds(15));
    }

    fn_free(pa);
    dlclose(lib);
}

}  // namespace ss
