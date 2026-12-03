#pragma once

#include "skyrim_cinema/edit_sequence.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace skyrim_cinema {
/// Top-down tightly packed R8G8B8A8 image buffer (`width * height * 4` bytes).
struct RgbaFrame {
  int width{0};
  int height{0};
  std::vector<std::uint8_t> pixels{};

  [[nodiscard]] bool valid() const noexcept {
    return width > 0 && height > 0 &&
           pixels.size() == static_cast<std::size_t>(width) *
                                static_cast<std::size_t>(height) * 4ULL;
  }
};

struct Mp4Metadata {
  bool valid{false};
  bool has_audio{false};
  int width{0};
  int height{0};
  double fps{30.0};
  double duration_seconds{0.0};
  std::uint64_t byte_size{0};
};

struct PngMetadata {
  bool valid{false};
  int width{0};
  int height{0};
  std::uint64_t byte_size{0};
};

/// Converts and resizes 8-bit DXGI surface (`R8G8B8A8` or `B8G8R8A8`) into
/// tightly packed top-down BGRA32 (`dst_w * 4` stride, alpha = 255) suitable
/// for MF `MFVideoFormat_RGB32`.
void convert_backbuffer_to_bgra32(const std::uint8_t *src_pixels, int src_w,
                                  int src_h, int src_pitch, bool src_is_bgra,
                                  int dst_w, int dst_h,
                                  std::uint8_t *dst_bgra) noexcept;

/// Converts MF `RGB32` (BGRA32 with signed stride) into a top-down `RgbaFrame`,
/// scaling cleanly down to `dst_w x dst_h`.
void convert_bgra32_to_rgba32(const std::uint8_t *src_pixels, int src_w,
                              int src_h, std::int32_t src_stride, int dst_w,
                              int dst_h, RgbaFrame &out) noexcept;

/// Composites `primary` (and optional `partner` for dissolves/wipes) into `out`
/// with pixel-accurate transitions (`Fade Black`, `Fade White`, `Dip Black`,
/// `Cross Dissolve`, `Wipe Left`, `Wipe Right`) and `opacity`.
void composite_transition_frame(const RgbaFrame &primary,
                                const RgbaFrame *partner, TransitionType type,
                                float progress, bool is_outgoing, float opacity,
                                RgbaFrame &out);

/// Bilinearly crops normalized region `[u0..u1] x [v0..v1]` from `src` into
/// `dst_w x dst_h` `RGBA32`. Handles `&out == &src` safely.
void crop_and_scale_rgba_frame(const RgbaFrame &src, float u0, float v0,
                               float u1, float v1, int dst_w, int dst_h,
                               RgbaFrame &out);

/// Full specification for the 2-line broadcast Lower-Third title pill.
struct TitleOverlaySpec {
  std::string_view headline;
  std::string_view subtitle{};
  int position_mode{0};     // 0=BL, 1=BC, 2=TC, 3=BR, 4=TL, 5=TR, 6=ML, 7=C, 8=MR
  float offset_x_pct{0.0F}; // [-45, +45] % of frame width
  float offset_y_pct{0.0F}; // [-45, +45] % of frame height
  float scale{1.0F};        // [0.6, 2.0]
  float box_opacity{0.72F}; // [0.0, 1.0]
  int accent_theme{0};      // 0=Nordic Gold, 1=Slate Blue, 2=Crimson Rec, 3=Minimal
  bool safe_margin{true};   // true=10% Title Safe, false=4% tight edge
};

/// Renders a configurable 2-line broadcast Lower-Third pill onto `frame`.
void burn_title_overlay_rgba(RgbaFrame &frame, const TitleOverlaySpec &spec,
                             float alpha);

/// Renders a crisp bitmap title / lower-third pill overlay directly onto `frame`
/// (`position_mode`: 0..8, `alpha` in `[0,1]`).
void burn_title_overlay_rgba(RgbaFrame &frame, std::string_view text,
                             int position_mode, float alpha);

/// Renders a clean procedural slate frame (`width x height` RGBA32) for
/// manifest-only clips.
void render_slate_rgba_frame(int width, int height, std::uint32_t accent_rgb,
                             double phase_seconds, RgbaFrame &out);

/// byte size of an `.mp4` file via `IMFSourceReader`.
[[nodiscard]] Mp4Metadata
probe_mp4_metadata(const std::filesystem::path &mp4_path) noexcept;

/// Returns `requested_path` when `overwrite_existing` is true or unused;
/// otherwise disambiguates cleanly (`Name (1).ext`, `Name (2).ext`, ...)
/// without touching existing files.
[[nodiscard]] std::filesystem::path
resolve_unique_export_path(const std::filesystem::path &requested_path,
                           bool overwrite_existing) noexcept;

/// Extracts normalized [0.0, 1.0] peak amplitudes binned into `bucket_count`
/// bars for timeline A1 display. Returns empty vector if the MP4 has no audio
/// track or cannot be decoded.
[[nodiscard]] std::vector<float>
extract_mp4_waveform_peaks(const std::filesystem::path &mp4_path,
                           std::size_t bucket_count = 128) noexcept;

/// Decodes interleaved 48 kHz 16-bit stereo PCM for `[source_start,
/// source_end)` from an MP4 audio stream.
[[nodiscard]] bool decode_mp4_audio_segment(
    const std::filesystem::path &mp4_path, Timestamp source_start,
    Timestamp source_end,
    std::vector<std::int16_t> &out_pcm_48k_stereo) noexcept;

/// Writes a top-down `RgbaFrame` to a lossless `.png` file via Windows Imaging
/// Component (WIC).
[[nodiscard]] bool write_png_rgba(const RgbaFrame &frame,
                                  const std::filesystem::path &png_path,
                                  std::string *out_error = nullptr) noexcept;

/// Atomically writes a top-down `RgbaFrame` to `.tmp` and renames to `png_path`.
[[nodiscard]] bool
write_png_rgba_atomic(const RgbaFrame &frame,
                      const std::filesystem::path &png_path,
                      std::string *out_error = nullptr) noexcept;

/// Probes dimensions and byte size of a `.png` file via WIC without full pixel
/// allocation.
[[nodiscard]] PngMetadata
probe_png_metadata(const std::filesystem::path &png_path) noexcept;

/// Decodes a `.png` file via WIC into `RGBA32` (`out_frame`), scaling cleanly to
/// fit within `max_w x max_h` while preserving aspect ratio.
[[nodiscard]] bool read_png_rgba(const std::filesystem::path &png_path,
                                 int max_w, int max_h, RgbaFrame &out_frame,
                                 std::string *out_error = nullptr) noexcept;
} // namespace skyrim_cinema
