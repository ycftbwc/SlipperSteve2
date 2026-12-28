#include "render/capture.hpp"

#include <cstring>
#include <filesystem>
#include <vector>
#include <zlib.h>

namespace ss {

namespace {

void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void append_chunk(std::vector<uint8_t>& out, const char type[4],
                  const uint8_t* data, size_t len) {
    append_be32(out, static_cast<uint32_t>(len));
    const size_t type_off = out.size();
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(type),
               reinterpret_cast<const uint8_t*>(type) + 4);
    if (len > 0 && data) {
        out.insert(out.end(), data, data + len);
    }
    const uLong crc = ::crc32(
        0L, out.data() + type_off, static_cast<uInt>(4 + len));
    append_be32(out, static_cast<uint32_t>(crc));
}

std::string shell_single_quote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    out.push_back('\'');
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('\'');
    return out;
}

void ensure_parent_dir(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
}

}  // namespace

bool write_png_rgba(const std::string& path, uint32_t width, uint32_t height,
                    const uint8_t* rgba_bottom_up) {
    if (path.empty() || width == 0 || height == 0 || !rgba_bottom_up) return false;
    ensure_parent_dir(path);

    const size_t row_bytes = static_cast<size_t>(width) * 4u;
    const size_t raw_size = static_cast<size_t>(height) * (1u + row_bytes);
    std::vector<uint8_t> raw(raw_size);
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t* dst = raw.data() + static_cast<size_t>(y) * (1u + row_bytes);
        dst[0] = 0u;  // filter type None
        const uint32_t src_y = height - 1u - y;  // flip GL bottom-up -> PNG top-down
        const uint8_t* src = rgba_bottom_up + static_cast<size_t>(src_y) * row_bytes;
        std::memcpy(dst + 1u, src, row_bytes);
    }

    uLongf comp_cap = ::compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> comp(comp_cap);
    if (::compress2(comp.data(), &comp_cap, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) {
        return false;
    }

    std::vector<uint8_t> png;
    png.reserve(comp_cap + 128u);
    static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    uint8_t ihdr[13]{};
    ihdr[0] = static_cast<uint8_t>((width >> 24) & 0xFFu);
    ihdr[1] = static_cast<uint8_t>((width >> 16) & 0xFFu);
    ihdr[2] = static_cast<uint8_t>((width >> 8) & 0xFFu);
    ihdr[3] = static_cast<uint8_t>(width & 0xFFu);
    ihdr[4] = static_cast<uint8_t>((height >> 24) & 0xFFu);
    ihdr[5] = static_cast<uint8_t>((height >> 16) & 0xFFu);
    ihdr[6] = static_cast<uint8_t>((height >> 8) & 0xFFu);
    ihdr[7] = static_cast<uint8_t>(height & 0xFFu);
    ihdr[8] = 8u;   // bit depth
    ihdr[9] = 6u;   // color type RGBA
    ihdr[10] = 0u;  // compression deflate
    ihdr[11] = 0u;  // filter
    ihdr[12] = 0u;  // interlace none
    append_chunk(png, "IHDR", ihdr, sizeof(ihdr));
    append_chunk(png, "IDAT", comp.data(), static_cast<size_t>(comp_cap));
    append_chunk(png, "IEND", nullptr, 0u);

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    return written == png.size();
}

ClipRecorder::~ClipRecorder() {
    stop();
}

bool ClipRecorder::start(const std::string& path, uint32_t width, uint32_t height, uint32_t fps) {
    stop();
    if (path.empty() || width == 0 || height == 0 || fps == 0) return false;
    ensure_parent_dir(path);
    const std::string cmd =
        "ffmpeg -y -loglevel error -f rawvideo -pix_fmt rgba -s " +
        std::to_string(width) + "x" + std::to_string(height) +
        " -r " + std::to_string(fps) +
        " -i - -vf vflip -c:v libx264 -preset veryfast -crf 18 -pix_fmt yuv420p " +
        shell_single_quote(path);
    pipe_ = ::popen(cmd.c_str(), "w");
    if (!pipe_) return false;
    width_ = width;
    height_ = height;
    frames_written_ = 0;
    return true;
}

bool ClipRecorder::write_frame_rgba(const uint8_t* rgba_bottom_up, size_t byte_count) {
    if (!pipe_ || !rgba_bottom_up) return false;
    const size_t expected = static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4u;
    if (byte_count < expected) return false;
    if (std::fwrite(rgba_bottom_up, 1, expected, pipe_) != expected) {
        return false;
    }
    ++frames_written_;
    return true;
}

void ClipRecorder::stop() {
    if (pipe_) {
        std::fflush(pipe_);
        ::pclose(pipe_);
        pipe_ = nullptr;
    }
    width_ = 0;
    height_ = 0;
}

}  // namespace ss
