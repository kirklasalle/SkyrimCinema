#pragma once

#include "skyrim_cinema/camera_profiles.h"
#include "skyrim_cinema/camera_rig_solver.h"

#include <array>
#include <cstdint>
#include <vector>

namespace skyrim_cinema {

enum class PlayableCameraMode : std::uint8_t {
  free_rig = 0,
  third_person_follow = 1,
  player_pov_free = 2,
};

enum class CameraViewMode {
  first_person = 0,
  third_person = 1,
};

enum class OperatorWheelMode {
  focus = 0,
  stops = 1,
  zoom = 2,
};

inline constexpr float kMinFocalLengthMm = 8.0F;
inline constexpr float kMaxFocalLengthMm = 200.0F;
inline constexpr float kMinLensFovDegrees = 10.0F;
inline constexpr float kMaxLensFovDegrees = 135.0F;

struct LensSettings {
  bool enabled{false};
  bool auto_focus{true};
  float focus_distance{220.0F};
  float f_stop{4.0F};
  float dof_strength_scale{1.0F};
};

struct LensImageSpaceParams {
  bool active{false};
  float brightness_mult{1.0F};
  float dof_strength{0.0F};
  float dof_distance{220.0F};
  float dof_range{250.0F};
};

struct ObserverOrbitState {
  float distance{220.0F};
  float yaw_offset_rad{0.45F};
  float pitch_rad{0.35F};
};

struct CameraSlotLockState {
  bool locked{false};
  bool world_lock{false}; // true=Tripod Lock-Off in world; false=Follow Lock-Off
  Vector3 locked_world_pos{};
  float locked_pitch_rad{0.0F};
  float locked_yaw_rad{0.0F};
};

struct CameraOperatorState {
  bool active{false};
  CameraViewMode view_mode{CameraViewMode::first_person};
  OperatorWheelMode wheel_mode{OperatorWheelMode::focus};
  LensSettings lens{};
  ObserverOrbitState observer{};
  std::array<CameraSlotLockState, kMaxProfileRigs> slot_locks{};
  bool show_3d_props{true};
  bool show_preview_monitor{true};
  bool walkable_follow_mode{false};
  PlayableCameraMode camera_mode{PlayableCameraMode::free_rig};
  bool sync_first_person_fov{true};
  bool pov_override_fov{false};
  bool hide_game_hud_on_rec{false};
  float dutch_roll_deg{0.0F}; // [-45, +45]
};

struct CameraOperatorInput {
  float move_forward{0.0F};
  float move_right{0.0F};
  float move_up{0.0F};
  float look_dx_px{0.0F};
  float look_dy_px{0.0F};
  float wheel_steps{0.0F};
  bool shift_held{false};
  bool ctrl_held{false};
  bool alt_held{false};
  bool focus_chord_held{false};
  bool stops_chord_held{false};
  bool zoom_chord_held{false};
  bool select_focus_mode_pressed{false};
  bool select_stops_mode_pressed{false};
  bool select_zoom_mode_pressed{false};
  bool toggle_view_pressed{false};
  bool toggle_lock_pressed{false};
  bool focus_near_pressed{false};
  bool focus_far_pressed{false};
  bool stop_down_pressed{false};
  bool stop_up_pressed{false};
  bool reset_rig_pressed{false};
};

struct WorldProjectionMatrix {
  bool valid{false};
  float m[4][4]{};
  float port_left{0.0F};
  float port_right{1.0F};
  float port_top{1.0F};
  float port_bottom{0.0F};
};

struct ProjectedScreenPoint {
  float x{0.0F};
  float y{0.0F};
  float depth{0.0F};
  bool visible{false};
};

struct PropLineSegment {
  Vector3 a{};
  Vector3 b{};
  int kind{0}; // 0=body, 1=lens/mattebox, 2=tripod, 3=frustum, 4=focus_plane
};

/// Steps along the standard 1/3-stop cinema T-stop ladder (`f/1.4`..`f/16`).
/// Positive steps open the aperture (lower f-number, brighter, shallower DoF);
/// negative steps stop down (higher f-number, darker, deeper focus).
[[nodiscard]] float step_f_stop(float current_f_stop, float steps) noexcept;

/// Converts a 35mm full-frame equivalent focal length (`8mm`..`200mm`) into
/// horizontal field of view in degrees (clamped cleanly to safe limits).
[[nodiscard]] float focal_length_mm_to_fov_deg(float focal_mm) noexcept;

/// Converts horizontal field of view in degrees into a 35mm full-frame
/// equivalent focal length in millimeters (`8mm`..`200mm`).
[[nodiscard]] float fov_deg_to_focal_length_mm(float fov_deg) noexcept;

/// Steps optical zoom in millimeters (`8mm`..`200mm`) by scroll wheel steps.
[[nodiscard]] float step_focal_length_mm(float current_focal_mm,
                                           float wheel_steps) noexcept;

/// Returns a short display label for the active wheel lens mode.
[[nodiscard]] const char *
operator_wheel_mode_label(OperatorWheelMode mode) noexcept;

/// Returns a short optical category label (`"Ultra-Wide"`, `"Wide"`,
/// `"Standard"`, `"Portrait"`, `"Telephoto"`).
[[nodiscard]] const char *focal_length_class_label(float focal_mm) noexcept;

/// Updates camera rig offset, aim, Lock-Off state, observer 3rd-person
/// orbit/zoom, focus pull, stop pull, and 8-200mm lens zoom deterministically.
void step_camera_operator(CameraOperatorState &state, CameraRig &active_rig,
                          const CameraRig &baseline_rig,
                          const SolvedCameraPose &rig_world_pose,
                          const CameraOperatorInput &input,
                          float dt_sec,
                          CameraSlotLockState *active_lock = nullptr) noexcept;

/// Computes Skyrim ImageSpace brightness & Depth-of-Field parameters using
/// 35mm full-frame thin-lens optical equations from focal length, T-stop, and
/// focus/subject distance.
[[nodiscard]] LensImageSpaceParams
compute_lens_imagespace_params(const LensSettings &lens,
                               float subject_distance,
                               float focal_length_mm = 35.0F) noexcept;

/// Computes the 3rd-person observer FreeCamera pose orbiting around an active
/// cinema camera rig so the operator can inspect/position it in 3D space.
[[nodiscard]] SolvedCameraPose
solve_third_person_observer_pose(const SolvedCameraPose &rig_pose,
                                 const ObserverOrbitState &obs) noexcept;

/// Projects a 3D Skyrim world point into ImGui screen coordinates using the
/// captured `NiCamera::worldToCam` matrix and `NiRect` viewport.
[[nodiscard]] ProjectedScreenPoint
project_world_point(const WorldProjectionMatrix &proj, const Vector3 &world_pt,
                    float screen_w, float screen_h) noexcept;

/// Generates a 3D cinema camera wireframe (body, matte box lens hood, top handle,
/// tripod legs, FOV frustum, and live focus plane indicator) in world space.
[[nodiscard]] std::vector<PropLineSegment>
build_camera_prop_wireframe(const SolvedCameraPose &rig_pose,
                            float focus_distance) noexcept;

} // namespace skyrim_cinema
