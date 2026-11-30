#pragma once

#include "skyrim_cinema/camera_profiles.h"
#include "skyrim_cinema/camera_rig_solver.h"
#include "skyrim_cinema/replay_file.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace skyrim_cinema {

struct LiveTelemetrySnapshot {
  bool valid{false};
  std::size_t actor_count{0};
  std::uint64_t location_id{0};
  Vector3 player_pos{};
  std::array<std::string, kMaxActors> actor_names{};
  bool free_cam_active{false};
  std::string active_rig_id{};
};

/// Game-thread SKSE TaskInterface bridge for Phase 1C actor capture and live
/// `PlayerCamera` / `FreeCameraState` control. All `RE::` accesses are isolated
/// inside scheduled game-thread tasks (never called on the DX11 Present thread).
class SkyrimSceneBridge {
public:
  SkyrimSceneBridge() = default;
  ~SkyrimSceneBridge() = default;

  SkyrimSceneBridge(const SkyrimSceneBridge &) = delete;
  SkyrimSceneBridge &operator=(const SkyrimSceneBridge &) = delete;

  void schedule_game_thread_tick(bool capturing_telemetry,
                                 Timestamp capture_elapsed,
                                 ReplayCaptureSession *session,
                                 const CameraRig *live_rig_override,
                                 bool release_live_cam,
                                 const SceneFrame *replay_frame_override,
                                 bool apply_replay_actors,
                                 const Vector3 &scene_origin,
                                 double elapsed_seconds);

  void release_camera_now() noexcept;
  [[nodiscard]] LiveTelemetrySnapshot latest_snapshot() const;

private:
  std::atomic<bool> task_in_flight_{false};
  mutable std::mutex snapshot_mutex_{};
  LiveTelemetrySnapshot snapshot_{};

  // Game-thread-only tracking state (accessed strictly inside AddTask lambdas)
  Timestamp last_sample_elapsed_{Timestamp::min()};
  std::uint64_t prev_location_id_{0};
  Vector3 prev_player_pos_{};
  bool have_prev_sample_{false};
  bool we_enabled_freecam_{false};
  float saved_world_fov_{80.0F};
};

} // namespace skyrim_cinema
