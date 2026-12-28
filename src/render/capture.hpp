#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ss {

/// Writes a GL bottom-up RGBA8 framebuffer buffer as a standard top-down PNG using zlib.
bool write_png_rgba(const std::string& path, uint32_t width, uint32_t height,
                    const uint8_t* rgba_bottom_up);

/// Captures GL RGBA8 backbuffer frames and streams them directly into ffmpeg libx264 MP4.
class ClipRecorder {
public:
    ClipRecorder() = default;
    ~ClipRecorder();

    ClipRecorder(const ClipRecorder&) = delete;
    ClipRecorder& operator=(const ClipRecorder&) = delete;

    bool start(const std::string& path, uint32_t width, uint32_t height, uint32_t fps);
    bool write_frame_rgba(const uint8_t* rgba_bottom_up, size_t byte_count);
    void stop();

    bool is_active() const { return pipe_ != nullptr; }
    uint32_t frames_written() const { return frames_written_; }

private:
    FILE* pipe_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t frames_written_ = 0;
};

}  // namespace ss
