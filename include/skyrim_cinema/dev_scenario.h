#pragma once

#include "skyrim_cinema/camera_operator.h"
#include "skyrim_cinema/camera_profiles.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace skyrim_cinema {

enum class KeyframeEasing : std::uint8_t {
  smoothstep = 0,
  linear = 1,
  ease_in_out = 2,
  whip_snap = 3,
  hold = 4,
};

[[nodiscard]] float apply_keyframe_easing(KeyframeEasing easing,
                                          float u) noexcept;

/// A single timed camera/lens keyframe inside a programmatic DEV test scenario.
struct DevScenarioKeyframe {
  double time_sec{0.0};
  Vector3 offset_delta{};
  Vector3 rotation_delta_deg{};
  float focal_length_mm{0.0F}; // 0 = hold prior/baseline, else [8, 200]
  float focus_distance{0.0F};  // 0 = hold prior/baseline, else [15, 4000]
  float f_stop{0.0F};          // 0 = hold prior/baseline, else [1.4, 16]
  int switch_rig_index{-1};    // -1 = keep active rig, else [0, 3]
  KeyframeEasing easing{KeyframeEasing::smoothstep};
  float roll_deg{0.0F}; // [-45, +45]
  std::string pov_snap{}; // "", "first_person", "third_person"
};

/// Declarative JSON scenario manifest for opt-in batch DEV launch & capture tests
/// as well as the unified Cinematic Shot Library presets.
struct DevScenario {
  std::string id;
  std::string category{"general"}; // scale, moves, lens, special, multicam, general
  std::string description;
  std::string name;
  std::string autoload_save; // "", "most_recent", or save filename (no path separators)
  std::string profile_id;
  std::string profile_file;  // Optional custom profile JSON path (relative or absolute)
  int selected_rig{0};
  std::string rig_anchor; // "", scene_origin, player, actor_a, actor_b, midpoint, player_pov, actor_b_pov
  std::string rig_motion; // "", fixed, follow, dolly, orbit, panorama_360, whip_pan
  bool has_initial_offset{false};
  Vector3 initial_offset{};
  bool has_initial_rotation{false};
  Vector3 initial_rotation_deg{};
  float initial_roll_deg{0.0F}; // [-45, +45]
  bool walkable_follow{true};
  bool player_pov_free{false};
  std::string initial_pov{}; // "", "first_person", "third_person"
  bool hide_game_hud_on_rec{false};
  bool sync_first_person_fov{true};
  bool pov_override_fov{false};
  bool live_camera_preview{false};
  bool lens_fx_enabled{true};
  bool auto_focus{false};
  float initial_focal_length_mm{0.0F};
  float initial_focus_distance{220.0F};
  float initial_f_stop{4.0F};
  std::string take_label;
  std::string export_filename;
  std::string resolution_preset{"1080p"};
  float master_fade_in_sec{0.0F};
  float master_fade_out_sec{0.0F};
  std::string lower_third_text;
  std::string lower_third_subtitle;
  float lower_third_start_sec{0.0F};
  float lower_third_duration_sec{3.5F};
  float lower_third_fade_sec{0.35F};
  int lower_third_position{0}; // 0..8 (9-point screen grid)
  float lower_third_offset_x_pct{0.0F};
  float lower_third_offset_y_pct{0.0F};
  float lower_third_scale{1.0F};
  float lower_third_box_opacity{0.72F};
  int lower_third_accent_theme{0};
  bool lower_third_safe_margin{true};
  bool auto_queue_take_to_timeline{true};
  std::vector<DevScenarioKeyframe> keyframes;
};

[[nodiscard]] const char* keyframe_easing_to_string(
    KeyframeEasing easing) noexcept;

[[nodiscard]] std::string sanitize_shot_id(std::string_view raw);

/// Loads, validates, and sorts keyframes for a DEV scenario manifest JSON file.
/// Throws std::runtime_error on invalid paths, malformed JSON, or out-of-range values.
[[nodiscard]] DevScenario load_dev_scenario(const std::filesystem::path& path);

/// Validates and atomically writes a DevScenario / Shot Library preset JSON file.
/// Throws std::runtime_error on validation failures or Windows file I/O errors.
void save_dev_scenario(const DevScenario& scenario,
                       const std::filesystem::path& path);

/// Scans `shots_dir` for `*.json`, validates each via `load_dev_scenario`, skips
/// unreadable/invalid files gracefully, and returns them sorted by category and id.
[[nodiscard]] std::vector<DevScenario> load_shot_library(
    const std::filesystem::path& shots_dir);

/// Evaluates interpolated camera rig transform, focal length, lens focus/T-stop,
/// and active rig slot index at recording timestamp `elapsed_sec`.
void evaluate_dev_scenario_at(const DevScenario& scenario,
                              double elapsed_sec,
                              const CameraRig& baseline_rig,
                              CameraRig& io_rig,
                              LensSettings& io_lens,
                              int& io_rig_index,
                              std::string* out_pov_snap = nullptr,
                              bool* out_fast_damping = nullptr) noexcept;

} // namespace skyrim_cinema
