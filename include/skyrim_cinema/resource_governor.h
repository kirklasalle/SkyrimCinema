#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace skyrim_cinema {

enum class ResourcePressure : std::uint8_t {
  normal = 0,
  elevated = 1,
  critical = 2
};

struct ResourceSample {
  std::uint64_t vram_usage_bytes{0};
  std::uint64_t vram_budget_bytes{0};
  double present_frame_ms{16.67};
  std::uint64_t working_set_bytes{0};
  std::uint64_t task_duration_us{0};
  std::size_t encoder_queue_depth{0};
  std::uint64_t dropped_frames{0};
  std::uint64_t wasapi_underruns{0};
  bool hardware_h264_active{true};
};

struct GovernorPolicy {
  ResourcePressure pressure{ResourcePressure::normal};
  int target_staging_slots{3};
  int preview_max_width{960};
  int preview_max_height{540};
  int exporter_yield_ms{0};
  bool allow_new_gpu_alloc{true};
  double vram_ratio{0.0};
  double present_ema_ms{16.67};
  double present_p50_ms{16.67};
  double present_p95_ms{16.67};
  double present_p99_ms{16.67};
};

/// Closed-loop resource pressure classifier with 3% downward hysteresis,
/// zero-allocation Present percentile tracking, and stress CSV formatting.
class ResourceGovernor {
public:
  static constexpr std::size_t kPresentWindow = 120U;

  void reset() noexcept;

  /// Records a single DX11 `Present` frame delta (clamped cleanly to 0..500 ms).
  void record_present_ms(double ms) noexcept;

  /// Evaluates current VRAM + frame-time headroom and updates hysteresis state.
  [[nodiscard]] GovernorPolicy evaluate(const ResourceSample &sample) noexcept;

  [[nodiscard]] ResourcePressure current_pressure() const noexcept {
    return pressure_;
  }
  [[nodiscard]] double present_ema_ms() const noexcept { return present_ema_ms_; }

  [[nodiscard]] static const char *pressure_label(ResourcePressure p) noexcept;
  [[nodiscard]] static std::string format_telemetry_csv_header();
  [[nodiscard]] static std::string
  format_telemetry_csv_row(double elapsed_s, std::string_view tier_tag,
                           const ResourceSample &sample,
                           const GovernorPolicy &policy);

private:
  void compute_percentiles(double &p50, double &p95,
                           double &p99) const noexcept;

  std::array<double, kPresentWindow> present_samples_{};
  std::size_t present_cursor_{0};
  std::size_t present_count_{0};
  bool has_ema_{false};
  double present_ema_ms_{16.67};
  ResourcePressure pressure_{ResourcePressure::normal};
};

} // namespace skyrim_cinema
