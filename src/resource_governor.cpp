#include "skyrim_cinema/resource_governor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace skyrim_cinema {

void ResourceGovernor::reset() noexcept {
  present_samples_.fill(0.0);
  present_cursor_ = 0;
  present_count_ = 0;
  has_ema_ = false;
  present_ema_ms_ = 16.67;
  pressure_ = ResourcePressure::normal;
}

void ResourceGovernor::record_present_ms(double ms) noexcept {
  if (!std::isfinite(ms) || ms <= 0.0) {
    return;
  }
  const double clamped = std::clamp(ms, 0.1, 500.0);
  present_samples_[present_cursor_] = clamped;
  present_cursor_ = (present_cursor_ + 1U) % kPresentWindow;
  if (present_count_ < kPresentWindow) {
    ++present_count_;
  }
  if (!has_ema_) {
    present_ema_ms_ = clamped;
    has_ema_ = true;
  } else {
    constexpr double kAlpha = 0.12;
    present_ema_ms_ = (kAlpha * clamped) + ((1.0 - kAlpha) * present_ema_ms_);
  }
}

void ResourceGovernor::compute_percentiles(double &p50, double &p95,
                                           double &p99) const noexcept {
  if (present_count_ == 0U) {
    p50 = present_ema_ms_;
    p95 = present_ema_ms_;
    p99 = present_ema_ms_;
    return;
  }
  std::array<double, kPresentWindow> sorted{};
  for (std::size_t i = 0; i < present_count_; ++i) {
    sorted[i] = present_samples_[i];
  }
  std::sort(sorted.begin(),
            sorted.begin() + static_cast<std::ptrdiff_t>(present_count_));

  auto pick = [&](double q) noexcept -> double {
    if (present_count_ == 1U) {
      return sorted[0];
    }
    const double pos = q * static_cast<double>(present_count_ - 1U);
    const auto idx = static_cast<std::size_t>(std::round(pos));
    return sorted[std::min(idx, present_count_ - 1U)];
  };
  p50 = pick(0.50);
  p95 = pick(0.95);
  p99 = pick(0.99);
}

GovernorPolicy
ResourceGovernor::evaluate(const ResourceSample &sample) noexcept {
  if (sample.present_frame_ms > 0.0 && present_count_ == 0U && !has_ema_) {
    present_ema_ms_ = std::clamp(sample.present_frame_ms, 0.1, 500.0);
    has_ema_ = true;
  }

  double vram_ratio = 0.0;
  if (sample.vram_budget_bytes > 0ULL) {
    vram_ratio = static_cast<double>(sample.vram_usage_bytes) /
                 static_cast<double>(sample.vram_budget_bytes);
    if (!std::isfinite(vram_ratio) || vram_ratio < 0.0) {
      vram_ratio = 0.0;
    }
  }

  const double ema = has_ema_ ? present_ema_ms_ : 16.67;

  // Hysteretic state transitions (3% downward VRAM band; 4-5 ms downward frame band
  // tuned so smooth 30-45 FPS legacy hardware stays NORMAL while real stutter yields).
  const bool enter_critical = (vram_ratio >= 0.92) || (ema > 55.0);
  const bool exit_critical = (vram_ratio <= 0.89) && (ema <= 50.0);
  const bool enter_elevated = (vram_ratio >= 0.85) || (ema > 40.0);
  const bool exit_elevated = (vram_ratio <= 0.82) && (ema <= 36.0);

  if (enter_critical) {
    pressure_ = ResourcePressure::critical;
  } else if (pressure_ == ResourcePressure::critical) {
    if (exit_critical) {
      pressure_ = exit_elevated ? ResourcePressure::normal
                                : ResourcePressure::elevated;
    }
  } else if (enter_elevated) {
    pressure_ = ResourcePressure::elevated;
  } else if (pressure_ == ResourcePressure::elevated) {
    if (exit_elevated) {
      pressure_ = ResourcePressure::normal;
    }
  }

  GovernorPolicy policy;
  policy.pressure = pressure_;
  policy.vram_ratio = vram_ratio;
  policy.present_ema_ms = ema;
  compute_percentiles(policy.present_p50_ms, policy.present_p95_ms,
                      policy.present_p99_ms);

  switch (pressure_) {
  case ResourcePressure::critical:
    policy.target_staging_slots = 2;
    policy.preview_max_width = 640;
    policy.preview_max_height = 360;
    policy.exporter_yield_ms = 4;
    policy.allow_new_gpu_alloc = false;
    break;
  case ResourcePressure::elevated:
    policy.target_staging_slots = 3;
    policy.preview_max_width = 640;
    policy.preview_max_height = 360;
    policy.exporter_yield_ms = 2;
    policy.allow_new_gpu_alloc = true;
    break;
  case ResourcePressure::normal:
  default:
    policy.target_staging_slots = 3;
    policy.preview_max_width = 960;
    policy.preview_max_height = 540;
    policy.exporter_yield_ms = 0;
    policy.allow_new_gpu_alloc = true;
    break;
  }
  return policy;
}

const char *ResourceGovernor::pressure_label(ResourcePressure p) noexcept {
  switch (p) {
  case ResourcePressure::critical:
    return "CRITICAL";
  case ResourcePressure::elevated:
    return "ELEVATED";
  case ResourcePressure::normal:
  default:
    return "NORMAL";
  }
}

std::string ResourceGovernor::format_telemetry_csv_header() {
  return "elapsed_s,tier_tag,vram_used_mib,vram_budget_mib,pressure_tier,"
         "present_p50_ms,present_p95_ms,present_p99_ms,task_avg_us,"
         "working_set_mib,encoder_q_depth,dropped_frames,wasapi_underruns,"
         "hw_mft\n";
}

std::string ResourceGovernor::format_telemetry_csv_row(
    double elapsed_s, std::string_view tier_tag, const ResourceSample &sample,
    const GovernorPolicy &policy) {
  std::string safe_tag;
  safe_tag.reserve(tier_tag.size());
  for (const char ch : tier_tag) {
    if (ch == ',' || ch == '\r' || ch == '\n') {
      safe_tag.push_back('_');
    } else {
      safe_tag.push_back(ch);
    }
  }
  if (safe_tag.empty()) {
    safe_tag = "tier0";
  }

  constexpr double kMiB = 1024.0 * 1024.0;
  const double used_mib =
      static_cast<double>(sample.vram_usage_bytes) / kMiB;
  const double budget_mib =
      static_cast<double>(sample.vram_budget_bytes) / kMiB;
  const double ws_mib =
      static_cast<double>(sample.working_set_bytes) / kMiB;

  char buf[384]{};
  std::snprintf(
      buf, sizeof(buf),
      "%.2f,%s,%.1f,%.1f,%s,%.2f,%.2f,%.2f,%llu,%.1f,%zu,%llu,%llu,%d\n",
      std::max(0.0, elapsed_s), safe_tag.c_str(), used_mib, budget_mib,
      pressure_label(policy.pressure), policy.present_p50_ms,
      policy.present_p95_ms, policy.present_p99_ms,
      static_cast<unsigned long long>(sample.task_duration_us), ws_mib,
      sample.encoder_queue_depth,
      static_cast<unsigned long long>(sample.dropped_frames),
      static_cast<unsigned long long>(sample.wasapi_underruns),
      sample.hardware_h264_active ? 1 : 0);
  return std::string{buf};
}

} // namespace skyrim_cinema
