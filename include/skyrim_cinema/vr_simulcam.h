#pragma once

#include "skyrim_cinema/camera_operator.h"
#include "skyrim_cinema/camera_profiles.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace skyrim_cinema {

/// Tracked 6-DOF OpenVR hand/controller state for Handheld SimulCam & Wrist Slate.
struct VrControllerPose {
  Vector3 position{};
  Quaternion orientation{1.0F, 0.0F, 0.0F, 0.0F};
  bool valid{false};
  float trigger{0.0F}; // [0, 1]
  float grip{0.0F};    // [0, 1]
  float stick_x{0.0F}; // [-1, 1]
  float stick_y{0.0F}; // [-1, 1]
};

/// Tuning parameters for Handheld SimulCam stabilization, optical pulls, and 90 Hz safety.
struct VrSimulCamConfig {
  float position_smoothing_hz{12.0F};
  float rotation_smoothing_hz{10.0F};
  float horizon_level_strength{0.85F}; // 0 = raw wrist roll, 1 = locked to intentional_roll_deg
  float intentional_roll_deg{0.0F};    // [-45, +45]
  float focal_length_mm{35.0F};        // [8, 200]
  float focus_distance{220.0F};        // [15, 4000]
  float f_stop{2.8F};                  // [1.4, 16.0]
  float wrist_slate_width_m{0.28F};
  float wrist_slate_height_m{0.18F};
  float max_frame_budget_ms{11.11F};   // 90 Hz VR comfort ceiling
};

/// Virtual tripod slot captured from a tracked handheld controller pose.
struct VrTripodSlot {
  bool occupied{false};
  Vector3 world_position{};
  Quaternion world_orientation{1.0F, 0.0F, 0.0F, 0.0F};
  float focal_length_mm{35.0F};
  float focus_distance{220.0F};
  float f_stop{2.8F};
  std::string label;
};

/// Stabilized output pose, optics, tripod state, and 90 Hz frame-budget health.
struct VrSimulCamOutput {
  Vector3 position{};
  Quaternion orientation{1.0F, 0.0F, 0.0F, 0.0F};
  float pitch_deg{0.0F};
  float roll_deg{0.0F};
  float yaw_deg{0.0F};
  float fov_degrees{54.43F};
  float focal_length_mm{35.0F};
  float focus_distance{220.0F};
  float f_stop{2.8F};
  bool tripod_locked{false};
  int active_slot{0};
  bool comfort_budget_ok{true};
};

/// Pure C++20 Phase 6 Skyrim VR Handheld SimulCam kinematics & optical controller.
/// Decoupled from static openvr_api linkage so flatscreen Skyrim SE/AE keeps zero overhead.
class VrSimulCamEngine {
public:
  static constexpr std::size_t kTripodSlotCount = 4U;

  void reset() noexcept;

  [[nodiscard]] const VrSimulCamConfig &config() const noexcept { return config_; }
  void set_config(const VrSimulCamConfig &cfg) noexcept;

  /// Advances SLERP handheld smoothing, gyro horizon leveling, left-controller optics,
  /// tripod lock selection, and 90 Hz comfort monitoring cleanly on the VR render loop.
  [[nodiscard]] VrSimulCamOutput step(const VrControllerPose &right_hand,
                                      const VrControllerPose &left_hand,
                                      double dt_sec,
                                      double last_frame_ms) noexcept;

  /// Captures the current stabilized camera pose and optics into tripod slot `0..3`
  /// and locks onto that virtual tripod.
  bool drop_tripod(int slot_index, std::string_view label = "");

  bool select_tripod_slot(int slot_index) noexcept;
  void release_tripod_lock() noexcept;

  [[nodiscard]] const VrTripodSlot &slot(int slot_index) const noexcept;
  [[nodiscard]] bool is_tripod_locked() const noexcept { return tripod_locked_; }
  [[nodiscard]] int active_slot() const noexcept { return active_slot_; }

  /// Exports a captured tripod slot into a standard `CameraRig` compatible with
  /// `CameraProfile` and `.screplay v2` unwarped 16:9 exports.
  [[nodiscard]] CameraRig export_slot_as_camera_rig(
      int slot_index, const Vector3 &anchor_origin) const;

  /// Intersects a pointing ray (right hand) with the left-wrist Director Slate quad.
  /// Returns true and normalized `(out_u, out_v)` in `[0, 1]` on hit.
  [[nodiscard]] static bool raycast_wrist_slate(
      const Vector3 &ray_origin, const Vector3 &ray_dir,
      const Vector3 &slate_center, const Quaternion &slate_rot, float width_m,
      float height_m, float &out_u, float &out_v) noexcept;

  /// Late-bound probe checking whether OpenVR (`openvr_api.dll`) is loaded in-process.
  [[nodiscard]] static bool is_openvr_module_loaded() noexcept;

private:
  VrSimulCamConfig config_{};
  bool has_filter_state_{false};
  Vector3 filtered_pos_{};
  Quaternion filtered_rot_{1.0F, 0.0F, 0.0F, 0.0F};
  std::array<VrTripodSlot, kTripodSlotCount> slots_{};
  int active_slot_{0};
  bool tripod_locked_{false};
};

} // namespace skyrim_cinema
