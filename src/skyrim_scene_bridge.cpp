#include "skyrim_scene_bridge.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <vector>

namespace skyrim_cinema {
namespace {

struct ActorDistPair {
  RE::Actor *actor{nullptr};
  float dist_sq{0.0F};
};

[[nodiscard]] std::uint64_t compute_location_id(RE::PlayerCharacter *player) {
  if (player == nullptr) {
    return 0ULL;
  }
  if (const auto *cell = player->GetParentCell(); cell != nullptr) {
    return static_cast<std::uint64_t>(cell->GetFormID());
  }
  if (const auto *ws = player->GetWorldspace(); ws != nullptr) {
    return static_cast<std::uint64_t>(ws->GetFormID());
  }
  return 0ULL;
}

} // namespace

void SkyrimSceneBridge::schedule_game_thread_tick(
    bool capturing_telemetry, Timestamp capture_elapsed,
    ReplayCaptureSession *session, const CameraRig *live_rig_override,
    bool release_live_cam, const SceneFrame *replay_frame_override,
    bool apply_replay_actors, const Vector3 &scene_origin,
    double elapsed_seconds) {
  const bool need_work = capturing_telemetry ||
                         (live_rig_override != nullptr) || release_live_cam ||
                         apply_replay_actors;
  if (!need_work) {
    return;
  }
  if (task_in_flight_.exchange(true, std::memory_order_acq_rel)) {
    return;
  }

  const auto *task_if = SKSE::GetTaskInterface();
  if (task_if == nullptr) {
    task_in_flight_.store(false, std::memory_order_release);
    return;
  }

  const bool has_rig = (live_rig_override != nullptr);
  const CameraRig rig_copy = has_rig ? *live_rig_override : CameraRig{};
  const bool has_replay = (replay_frame_override != nullptr);
  const SceneFrame replay_copy =
      has_replay ? *replay_frame_override : SceneFrame{};

  task_if->AddTask([this, capturing_telemetry, capture_elapsed, session, has_rig,
                    rig_copy, release_live_cam, has_replay, replay_copy,
                    apply_replay_actors, scene_origin, elapsed_seconds]() {
    try {
      auto *ui = RE::UI::GetSingleton();
      auto *player = RE::PlayerCharacter::GetSingleton();
      const bool in_menus_or_loading =
          (ui == nullptr) || ui->IsMenuOpen("Loading Menu") ||
          ui->IsMenuOpen("Main Menu");

      if (!in_menus_or_loading && player != nullptr &&
          player->GetParentCell() != nullptr) {
        const std::uint64_t loc_id = compute_location_id(player);
        auto *player_cell = player->GetParentCell();

        // Collect Player + up to 3 nearest living loaded NPCs in same cell.
        SceneFrame live_frame{};
        live_frame.timestamp = std::max(Timestamp::zero(), capture_elapsed);
        std::vector<ReplayActorMeta> meta_names;
        meta_names.reserve(kMaxActors);

        auto append_actor = [&](RE::Actor *act, bool is_player,
                                bool discontinuity) {
          if (act == nullptr || live_frame.actor_count >= kMaxActors) {
            return;
          }
          const RE::NiPoint3 pos = act->GetPosition();
          if (!std::isfinite(pos.x) || !std::isfinite(pos.y) ||
              !std::isfinite(pos.z)) {
            return;
          }
          const float ax = std::isfinite(act->GetAngleX()) ? act->GetAngleX() : 0.0F;
          const float ay = std::isfinite(act->GetAngleY()) ? act->GetAngleY() : 0.0F;
          const float az = std::isfinite(act->GetAngleZ()) ? act->GetAngleZ() : 0.0F;

          ActorState &st = live_frame.actors[live_frame.actor_count++];
          st.id = is_player ? 1ULL
                            : static_cast<std::uint64_t>(act->GetFormID());
          st.location_id = loc_id;
          st.position = Vector3{pos.x, pos.y, pos.z};
          st.orientation = euler_xyz_to_quaternion(ax, ay, az);
          st.discontinuity_before = discontinuity;

          const char *disp = act->GetDisplayFullName();
          meta_names.push_back(ReplayActorMeta{
              st.id,
              (disp != nullptr && disp[0] != '\0')
                  ? std::string{disp}
                  : (is_player ? std::string{"Player"} : std::string{"Actor"})});
        };

        const RE::NiPoint3 ppos = player->GetPosition();
        bool disc = false;
        if (have_prev_sample_) {
          const float dx = ppos.x - prev_player_pos_.x;
          const float dy = ppos.y - prev_player_pos_.y;
          const float dz = ppos.z - prev_player_pos_.z;
          const float dist_sq = dx * dx + dy * dy + dz * dz;
          if (loc_id != prev_location_id_ || dist_sq > 250000.0F) {
            disc = true;
          }
        }
        append_actor(player, true, disc);

        if (auto *proc = RE::ProcessLists::GetSingleton(); proc != nullptr) {
          std::vector<ActorDistPair> nearby;
          nearby.reserve(32U);
          for (auto &handle : proc->highActorHandles) {
            auto actor_ptr = handle.get();
            RE::Actor *npc = actor_ptr.get();
            if (npc == nullptr || npc == player || npc->IsDisabled() ||
                !npc->Is3DLoaded() || npc->GetParentCell() != player_cell) {
              continue;
            }
            const RE::NiPoint3 npos = npc->GetPosition();
            const float dx = npos.x - ppos.x;
            const float dy = npos.y - ppos.y;
            const float dz = npos.z - ppos.z;
            nearby.push_back(ActorDistPair{npc, dx * dx + dy * dy + dz * dz});
          }
          std::sort(nearby.begin(), nearby.end(),
                    [](const ActorDistPair &a, const ActorDistPair &b) {
                      return a.dist_sq < b.dist_sq;
                    });
          for (std::size_t i = 0; i < nearby.size() && live_frame.actor_count < kMaxActors;
               ++i) {
            append_actor(nearby[i].actor, false, disc);
          }
        }

        if (capturing_telemetry && session != nullptr &&
            live_frame.actor_count > 0 &&
            (last_sample_elapsed_ == Timestamp::min() ||
             live_frame.timestamp >= last_sample_elapsed_ + kMinSampleInterval)) {
          last_sample_elapsed_ = live_frame.timestamp;
          prev_location_id_ = loc_id;
          prev_player_pos_ = Vector3{ppos.x, ppos.y, ppos.z};
          have_prev_sample_ = true;
          (void)session->push_frame_from_game_thread(live_frame, meta_names);
        }

        // Optional actor placement during .screplay v2 multi-cam reshoot
        if (apply_replay_actors && has_replay) {
          for (std::size_t i = 0; i < replay_copy.actor_count && i < kMaxActors; ++i) {
            const auto &ra = replay_copy.actors[i];
            if (ra.id <= 1ULL) {
              continue; // Keep player camera/physics clean unless explicit actor
            }
            if (auto *npc = RE::TESForm::LookupByID<RE::Actor>(
                    static_cast<RE::FormID>(ra.id));
                npc != nullptr && npc->Is3DLoaded() &&
                npc->GetParentCell() == player_cell) {
              npc->SetPosition(RE::NiPoint3{ra.position.x, ra.position.y,
                                            ra.position.z},
                               true);
            }
          }
        }

        // Live 3D Camera Rig override via PlayerCamera FreeCameraState
        auto *cam = RE::PlayerCamera::GetSingleton();
        if (has_rig && cam != nullptr) {
          const SceneFrame *solve_frame =
              has_replay ? &replay_copy : &live_frame;
          const Vector3 effective_origin =
              (scene_origin.x == 0.0F && scene_origin.y == 0.0F &&
               scene_origin.z == 0.0F)
                  ? Vector3{ppos.x, ppos.y, ppos.z}
                  : scene_origin;
          const SolvedCameraPose pose = solve_camera_rig_pose(
              rig_copy, solve_frame, effective_origin, elapsed_seconds);

          if (!cam->IsInFreeCameraMode()) {
            saved_world_fov_ = cam->GetRuntimeData().worldFOV;
            cam->ToggleFreeCameraMode(false);
            we_enabled_freecam_ = true;
          }
          if (cam->IsInFreeCameraMode()) {
            if (auto *free_state = static_cast<RE::FreeCameraState *>(
                    cam->GetCameraState(RE::CameraState::kFree));
                free_state != nullptr) {
              free_state->translation = RE::NiPoint3{
                  pose.position.x, pose.position.y, pose.position.z};
              free_state->rotation =
                  RE::BSTPoint2<float>{pose.yaw_rad, pose.pitch_rad};
            }
            cam->GetRuntimeData().worldFOV = pose.fov_degrees;
          }
        } else if (release_live_cam && cam != nullptr && we_enabled_freecam_) {
          if (cam->IsInFreeCameraMode()) {
            cam->ToggleFreeCameraMode(false);
          }
          if (saved_world_fov_ >= 20.0F && saved_world_fov_ <= 120.0F) {
            cam->GetRuntimeData().worldFOV = saved_world_fov_;
          }
          we_enabled_freecam_ = false;
        }

        {
          std::lock_guard<std::mutex> lock(snapshot_mutex_);
          snapshot_.valid = true;
          snapshot_.actor_count = live_frame.actor_count;
          snapshot_.location_id = loc_id;
          snapshot_.player_pos = Vector3{ppos.x, ppos.y, ppos.z};
          for (std::size_t i = 0; i < kMaxActors; ++i) {
            snapshot_.actor_names[i] =
                (i < meta_names.size()) ? meta_names[i].name : std::string{};
          }
          snapshot_.free_cam_active =
              we_enabled_freecam_ && (cam != nullptr && cam->IsInFreeCameraMode());
          snapshot_.active_rig_id = has_rig ? rig_copy.id : std::string{};
        }
      } else if (release_live_cam && we_enabled_freecam_) {
        if (auto *cam = RE::PlayerCamera::GetSingleton(); cam != nullptr) {
          if (cam->IsInFreeCameraMode()) {
            cam->ToggleFreeCameraMode(false);
          }
          if (saved_world_fov_ >= 20.0F && saved_world_fov_ <= 120.0F) {
            cam->GetRuntimeData().worldFOV = saved_world_fov_;
          }
        }
        we_enabled_freecam_ = false;
      }
    } catch (const std::exception &err) {
      SKSE::log::warn("SkyrimSceneBridge task exception: {}", err.what());
    } catch (...) {
    }
    task_in_flight_.store(false, std::memory_order_release);
  });
}

void SkyrimSceneBridge::release_camera_now() noexcept {
  try {
    if (!we_enabled_freecam_) {
      return;
    }
    if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
      task_if->AddTask([this]() {
        try {
          if (auto *cam = RE::PlayerCamera::GetSingleton();
              cam != nullptr && we_enabled_freecam_) {
            if (cam->IsInFreeCameraMode()) {
              cam->ToggleFreeCameraMode(false);
            }
            if (saved_world_fov_ >= 20.0F && saved_world_fov_ <= 120.0F) {
              cam->GetRuntimeData().worldFOV = saved_world_fov_;
            }
            we_enabled_freecam_ = false;
          }
        } catch (...) {
        }
      });
    }
  } catch (...) {
  }
}

LiveTelemetrySnapshot SkyrimSceneBridge::latest_snapshot() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return snapshot_;
}

} // namespace skyrim_cinema
