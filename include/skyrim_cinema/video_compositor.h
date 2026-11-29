#pragma once

#include "skyrim_cinema/edit_sequence.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace skyrim_cinema
{
    /// Top-down tightly packed R8G8B8A8 image buffer (`width * height * 4` bytes).
    struct RgbaFrame
    {
        int width{0};
        int height{0};
        std::vector<std::uint8_t> pixels{};

        [[nodiscard]] bool valid() const noexcept
        {
            return width > 0 && height > 0 &&
                   pixels.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4ULL;
        }
    };

    struct Mp4Metadata
    {
        bool valid{false};
        int width{0};
        int height{0};
        double fps{30.0};
        double duration_seconds{0.0};
        std::uint64_t byte_size{0};
    };

    /// Converts and resizes 8-bit DXGI surface (`R8G8B8A8` or `B8G8R8A8`) into tightly packed
    /// top-down BGRA32 (`dst_w * 4` stride, alpha = 255) suitable for MF `MFVideoFormat_RGB32`.
    void convert_backbuffer_to_bgra32(
        const std::uint8_t* src_pixels,
        int src_w,
        int src_h,
        int src_pitch,
        bool src_is_bgra,
        int dst_w,
        int dst_h,
        std::uint8_t* dst_bgra) noexcept;

    /// Converts MF `RGB32` (BGRA32 with signed stride) into a top-down `RgbaFrame`,
    /// scaling cleanly down to `dst_w x dst_h`.
    void convert_bgra32_to_rgba32(
        const std::uint8_t* src_pixels,
        int src_w,
        int src_h,
        std::int32_t src_stride,
        int dst_w,
        int dst_h,
        RgbaFrame& out) noexcept;

    /// Composites `primary` (and optional `partner` for dissolves/wipes) into `out`
    /// with pixel-accurate transitions (`Fade Black`, `Fade White`, `Dip Black`,
    /// `Cross Dissolve`, `Wipe Left`, `Wipe Right`) and `opacity`.
    void composite_transition_frame(
        const RgbaFrame& primary,
        const RgbaFrame* partner,
        TransitionType type,
        float progress,
        bool is_outgoing,
        float opacity,
        RgbaFrame& out);

    /// Renders a clean procedural slate frame (`width x height` RGBA32) for manifest-only clips.
    void render_slate_rgba_frame(
        int width,
        int height,
        std::uint32_t accent_rgb,
        double phase_seconds,
        RgbaFrame& out);

    /// Probes duration, dimensions, FPS, and byte size of an `.mp4` file via `IMFSourceReader`.
    [[nodiscard]] Mp4Metadata probe_mp4_metadata(const std::filesystem::path& mp4_path) noexcept;

    /// Writes a top-down `RgbaFrame` to a lossless `.png` file via Windows Imaging Component (WIC).
    [[nodiscard]] bool write_png_rgba(
        const RgbaFrame& frame,
        const std::filesystem::path& png_path,
        std::string* out_error = nullptr) noexcept;
} // namespace skyrim_cinema
