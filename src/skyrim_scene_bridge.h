#pragma once

#include "skyrim_cinema/camera_operator.h"
#include "skyrim_cinema/camera_profiles.h"
#include "skyrim_cinema/camera_rig_solver.h"
#include "skyrim_cinema/key_conflicts.h"
#include "skyrim_cinema/replay_file.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace skyrim_cinema {

struct GameKeyBinding;

struct LiveTelemetrySnapshot {
  bool valid{false};
  std::size_t actor_count{0};
  std::uint64_t location_id{0};
  Vector3 player_pos{};
  std::array<std::string, kMaxActors> actor_names{};
  bool free_cam_active{false};
  bool third_person_follow_active{false};
  bool lens_override_active{false};
  std::string active_rig_id{};
  WorldProjectionMatrix projection{};
  std::size_t rig_pose_count{0};
  std::array<SolvedCameraPose, kMaxProfileRigs> all_rig_poses{};
  std::array<std::string, kMaxProfileRigs> all_rig_ids{};
  float active_subject_distance{220.0F};
  bool engine_first_person{false};
  bool engine_third_person{false};
  bool game_hud_hidden_by_cinema{false};
  bool game_music_muted_by_cinema{false};
  bool game_voice_muted_by_cinema{false};
  float active_roll_deg{0.0F};

  // Live Input & ControlMap diagnostics
  bool controlmap_valid{false};
  bool controlmap_ignore_kbm{false};
  std::uint32_t controlmap_enabled_bits{0U};
  std::uint32_t controlmap_missing_bits{0U};
  std::int8_t text_entry_count{0};
  bool console_open{false};
  bool menus_or_paused{false};
  bool engine_freecam_active{false};
  bool block_kbm_desired{false};
  bool controls_suspended_by_cinema{false};
  std::uint32_t watchdog_heal_count{0U};
  std::uint32_t manual_reset_count{0U};
};

/// Game-thread SKSE TaskInterface bridge for Phase 1C actor capture and live
/// `PlayerCamera` / `FreeCameraState` / `ThirdPersonState` / `ImageSpace`
/// control. All `RE::` accesses run inside scheduled game-thread tasks.
class SkyrimSceneBridge {
public:
  SkyrimSceneBridge() = default;
  ~SkyrimSceneBridge() {
    if (alive_) {
      alive_->store(false, std::memory_order_release);
    }
  }

  SkyrimSceneBridge(const SkyrimSceneBridge &) = delete;
  SkyrimSceneBridge &operator=(const SkyrimSceneBridge &) = delete;

  void schedule_game_thread_tick(
      bool capturing_telemetry, std::uint64_t capture_session_gen,
      bool force_discontinuity, Timestamp capture_elapsed,
      ReplayCaptureSession *session,
      const std::vector<CameraRig> *profile_rigs, int active_rig_index,
      const std::array<CameraSlotLockState, kMaxProfileRigs> &slot_locks,
      bool live_cam_active, bool operator_mode_active,
      CameraViewMode operator_view_mode,
      const ObserverOrbitState &observer_orbit, PlayableCameraMode camera_mode,
      bool sync_first_person_fov, bool pov_override_fov, float dutch_roll_deg,
      bool fast_damping, int one_shot_pov_cmd, bool want_hide_game_hud,
      bool want_mute_game_music, bool want_mute_game_voice,
      const LensSettings &lens_settings, bool release_live_cam,
      const SceneFrame *replay_frame_override, bool apply_replay_actors,
      const Vector3 &scene_origin, double elapsed_seconds,
      bool poll_typing_state);

  void set_ignore_keyboard_mouse_async(bool ignore) noexcept;
  void force_reset_controls_and_camera_async(const char *source) noexcept;
  void request_diagnostics_refresh_async() noexcept;
  void set_dev_autoload_save(std::string save_spec);
  void request_controlmap_rescan(
      std::function<void(std::vector<GameKeyBinding>)> on_complete);
  [[nodiscard]] static std::vector<GameKeyBinding>
  collect_live_control_map_on_game_thread();

  void release_camera_now() noexcept;
  [[nodiscard]] bool is_freecam_active() const noexcept {
    return we_enabled_freecam_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool is_typing_active() const noexcept {
    return typing_active_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::uint64_t last_task_duration_us() const noexcept {
    return last_task_duration_us_.load(std::memory_order_acquire);
  }
  [[nodiscard]] LiveTelemetrySnapshot latest_snapshot() const;

private:
  std::atomic<bool> task_in_flight_{false};
  std::atomic<bool> we_enabled_freecam_{false};
  std::atomic<bool> we_modified_third_person_{false};
  std::atomic<bool> we_modified_first_person_{false};
  std::atomic<bool> we_overrode_imagespace_{false};
  std::atomic<bool> we_hid_game_hud_{false};
  std::atomic<bool> we_muted_game_music_{false};
  std::atomic<bool> we_muted_game_voice_{false};
  float saved_music_volume_{1.0F};
  float saved_voice_volume_{1.0F};
  std::atomic<int> pending_pov_cmd_{0};
  std::atomic<bool> typing_active_{false};
  std::atomic<bool> block_kbm_desired_{false};
  std::atomic<bool> controls_suspended_atomic_{false};
  std::atomic<bool> watchdog_verify_pending_{false};
  std::atomic<bool> diag_refresh_requested_{false};
  std::atomic<std::uint32_t> watchdog_heal_count_{0U};
  std::atomic<std::uint32_t> manual_reset_count_{0U};
  std::atomic<bool> dev_autoload_pending_{false};
  std::atomic<std::uint64_t> last_task_duration_us_{0};
  std::mutex dev_autoload_mutex_{};
  std::string dev_autoload_save_{};
  mutable std::mutex snapshot_mutex_{};
  LiveTelemetrySnapshot snapshot_{};

  void sync_controls_and_diag_on_game_thread() noexcept;

  // Game-thread-only tracking state (accessed strictly inside AddTask lambdas)
  bool we_muted_music_mgr_{false};
  void *last_muted_music_type_{nullptr};
  std::uint64_t last_capture_gen_{0};
  Timestamp last_sample_elapsed_{Timestamp::min()};
  std::uint64_t prev_location_id_{0};
  Vector3 prev_player_pos_{};
  bool have_prev_sample_{false};
  ControlSuspensionTracker control_tracker_{};
  float saved_world_fov_{80.0F};
  float saved_fp_fov_{65.0F};
  bool have_saved_fp_fov_{false};
  std::vector<std::pair<void *, float>> actor_scan_scratch_{};
  std::vector<ReplayActorMeta> meta_scratch_{};
  std::chrono::steady_clock::time_point last_actor_scan_time_{};

  // Walkable 3rd-person follow saved state
  float saved_tp_zoom_offset_{0.0F};
  float saved_tp_pos_x_{0.0F};
  float saved_tp_pos_y_{0.0F};
  float saved_tp_pos_z_{0.0F};

  // ImageSpace DoF / Stop override saved pointer + lifetime guard
  void *saved_is_override_{nullptr};
  bool have_saved_is_override_{false};
  std::shared_ptr<std::atomic<bool>> alive_{
      std::make_shared<std::atomic<bool>>(true)};

  // Critically-damped Steadicam smoothing state (game thread only)
  bool have_smoothed_cam_{false};
  Vector3 smoothed_pos_{};
  Vector3 smoothed_look_{};
  float smoothed_fov_{80.0F};
  std::string last_cam_rig_id_{};
  CameraViewMode last_cam_view_mode_{CameraViewMode::first_person};
  std::chrono::steady_clock::time_point last_cam_tick_{};
};

} // namespace skyrim_cinema
