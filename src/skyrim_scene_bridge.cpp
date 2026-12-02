#include "skyrim_scene_bridge.h"
#include "skyrim_cinema/key_conflicts.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <utility>
#include <vector>

namespace skyrim_cinema {
namespace {

struct ActorDistPair {
  RE::Actor *actor{nullptr};
  float dist_sq{0.0F};
};

// File-local static storage so ImageSpaceManager::overrideBaseData never
// points into freed heap memory if shutdown races with an active override.
RE::ImageSpaceBaseData s_custom_is_base{};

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

void restore_imagespace_override(
    bool &have_saved_is_override, void *&saved_is_override,
    std::atomic<bool> &we_overrode_imagespace) noexcept {
  if (!we_overrode_imagespace.load(std::memory_order_acquire)) {
    return;
  }
  if (auto *ism = RE::ImageSpaceManager::GetSingleton(); ism != nullptr) {
    if (have_saved_is_override) {
      ism->overrideBaseData =
          reinterpret_cast<RE::ImageSpaceBaseData *>(saved_is_override);
    } else {
      ism->overrideBaseData = nullptr;
    }
  }
  have_saved_is_override = false;
  saved_is_override = nullptr;
  we_overrode_imagespace.store(false, std::memory_order_release);
}

void restore_third_person_state(
    RE::PlayerCamera *cam, std::atomic<bool> &we_modified_third_person,
    float saved_zoom, float saved_px, float saved_py, float saved_pz,
    float saved_fov) noexcept {
  if (!we_modified_third_person.load(std::memory_order_acquire) ||
      cam == nullptr) {
    return;
  }
  if (auto *tp = static_cast<RE::ThirdPersonState *>(
          cam->GetCameraState(RE::CameraState::kThirdPerson));
      tp != nullptr) {
    tp->posOffsetExpected = RE::NiPoint3{saved_px, saved_py, saved_pz};
    tp->targetZoomOffset = saved_zoom;
  }
  if (saved_fov >= 10.0F && saved_fov <= 140.0F) {
    cam->GetRuntimeData().worldFOV = saved_fov;
  }
  we_modified_third_person.store(false, std::memory_order_release);
}

constexpr std::uint32_t kSuspendControlMask =
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kMovement) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kLooking) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kActivate) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kMenu) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kPOVSwitch) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kFighting) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kSneaking) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kMainFour) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kWheelZoom) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kJumping) |
    static_cast<std::uint32_t>(RE::UserEvents::USER_EVENT_FLAG::kVATS);

void apply_control_suspension(bool suspend, bool &have_saved_ignore_km,
                              bool &saved_ignore_km, bool &have_saved_controls,
                              std::uint32_t &saved_controls) noexcept {
  auto *control_map = RE::ControlMap::GetSingleton();
  if (control_map == nullptr) {
    return;
  }
  auto &data = control_map->GetRuntimeData();
  if (suspend) {
    if (!have_saved_ignore_km) {
      saved_ignore_km = data.ignoreKeyboardMouse;
      have_saved_ignore_km = true;
    }
    if (!have_saved_controls) {
      saved_controls = data.enabledControls.underlying();
      have_saved_controls = true;
    }
    data.ignoreKeyboardMouse = true;
    const std::uint32_t cur_bits = data.enabledControls.underlying();
    const std::uint32_t to_disable = cur_bits & kSuspendControlMask;
    if (to_disable != 0U) {
      control_map->ToggleControls(
          static_cast<RE::UserEvents::USER_EVENT_FLAG>(to_disable), false);
    }
  } else {
    if (have_saved_controls) {
      const std::uint32_t cur_bits = data.enabledControls.underlying();
      const std::uint32_t to_enable =
          (saved_controls & ~cur_bits) & kSuspendControlMask;
      const std::uint32_t to_disable =
          (cur_bits & ~saved_controls) & kSuspendControlMask;
      if (to_enable != 0U) {
        control_map->ToggleControls(
            static_cast<RE::UserEvents::USER_EVENT_FLAG>(to_enable), true);
      }
      if (to_disable != 0U) {
        control_map->ToggleControls(
            static_cast<RE::UserEvents::USER_EVENT_FLAG>(to_disable), false);
      }
      have_saved_controls = false;
    }
    if (have_saved_ignore_km) {
      data.ignoreKeyboardMouse = saved_ignore_km;
      have_saved_ignore_km = false;
    }
  }
}

} // namespace

std::vector<GameKeyBinding>
SkyrimSceneBridge::collect_live_control_map_on_game_thread() {
  std::vector<GameKeyBinding> bindings;
  try {
    if (const auto *control_map = RE::ControlMap::GetSingleton();
        control_map != nullptr) {
      static constexpr std::array<
          std::pair<RE::ControlMap::InputContextID, const char *>, 4>
          kContexts = {{
              {RE::ControlMap::InputContextID::kGameplay, "Gameplay"},
              {RE::ControlMap::InputContextID::kMenuMode, "MenuMode"},
              {RE::ControlMap::InputContextID::kTFCMode, "TFCMode"},
              {RE::ControlMap::InputContextID::kConsole, "Console"},
          }};
      for (const auto &[ctx_id, ctx_name] : kContexts) {
        if (const auto *ctx = control_map->GetInputContext(ctx_id);
            ctx != nullptr) {
          const auto &kbd = ctx->deviceMappings[RE::INPUT_DEVICE::kKeyboard];
          for (const auto &mapping : kbd) {
            if (mapping.inputKey == RE::ControlMap::kInvalid) {
              continue;
            }
            const std::uint32_t vk = dinput_scancode_to_vk(mapping.inputKey);
            if (vk != 0 && !mapping.eventID.empty()) {
              bindings.push_back(
                  GameKeyBinding{vk, ctx_name, mapping.eventID.c_str()});
            }
          }
        }
      }
    }
  } catch (const std::exception &error) {
    SKSE::log::warn("ControlMap introspection fallback: {}", error.what());
  } catch (...) {
  }
  if (bindings.empty()) {
    bindings = default_skyrim_control_map();
  }
  return bindings;
}

void SkyrimSceneBridge::set_ignore_keyboard_mouse_async(bool ignore) noexcept {
  block_kbm_desired_.store(ignore, std::memory_order_release);
  try {
    if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
      task_if->AddTask([this, alive = alive_, ignore]() {
        if (!alive || !alive->load(std::memory_order_acquire)) {
          return;
        }
        try {
          apply_control_suspension(ignore, have_saved_ignore_km_,
                                   saved_ignore_km_, have_saved_controls_,
                                   saved_enabled_controls_);
        } catch (const std::exception &error) {
          SKSE::log::error("ControlMap ignoreKeyboardMouse error: {}",
                           error.what());
        } catch (...) {
        }
      });
    }
  } catch (...) {
  }
}

void SkyrimSceneBridge::request_controlmap_rescan(
    std::function<void(std::vector<GameKeyBinding>)> on_complete) {
  if (!on_complete) {
    return;
  }
  if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
    task_if->AddTask([cb = std::move(on_complete)]() mutable {
      auto bindings = collect_live_control_map_on_game_thread();
      cb(std::move(bindings));
    });
  }
}

void SkyrimSceneBridge::schedule_game_thread_tick(
    bool capturing_telemetry, std::uint64_t capture_session_gen,
    bool force_discontinuity, Timestamp capture_elapsed,
    ReplayCaptureSession *session, const std::vector<CameraRig> *profile_rigs,
    int active_rig_index,
    const std::array<CameraSlotLockState, kMaxProfileRigs> &slot_locks,
    bool live_cam_active, bool operator_mode_active,
    CameraViewMode operator_view_mode,
    const ObserverOrbitState &observer_orbit, bool walkable_follow_mode,
    const LensSettings &lens_settings, bool release_live_cam,
    const SceneFrame *replay_frame_override, bool apply_replay_actors,
    const Vector3 &scene_origin, double elapsed_seconds,
    bool poll_typing_state) {
  const bool have_rigs =
      (profile_rigs != nullptr && !profile_rigs->empty());
  const bool active_cam_request =
      have_rigs && (live_cam_active || operator_mode_active);
  const bool need_cleanup =
      release_live_cam &&
      (we_enabled_freecam_.load(std::memory_order_acquire) ||
       we_modified_third_person_.load(std::memory_order_acquire) ||
       we_overrode_imagespace_.load(std::memory_order_acquire));
  const bool need_work = capturing_telemetry || active_cam_request ||
                         need_cleanup || apply_replay_actors ||
                         poll_typing_state ||
                         block_kbm_desired_.load(std::memory_order_acquire) ||
                         have_saved_controls_ || have_saved_ignore_km_;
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

  std::vector<CameraRig> rigs_copy;
  if (have_rigs) {
    const std::size_t count =
        std::min<std::size_t>(profile_rigs->size(), kMaxProfileRigs);
    rigs_copy.assign(profile_rigs->begin(),
                     profile_rigs->begin() + static_cast<std::ptrdiff_t>(count));
  }
  const int safe_rig_idx =
      rigs_copy.empty()
          ? 0
          : std::clamp(active_rig_index, 0,
                       static_cast<int>(rigs_copy.size()) - 1);
  const bool has_replay = (replay_frame_override != nullptr);
  const SceneFrame replay_copy =
      has_replay ? *replay_frame_override : SceneFrame{};

  const std::array<CameraSlotLockState, kMaxProfileRigs> slot_locks_copy =
      slot_locks;

  task_if->AddTask([this, alive = alive_, capturing_telemetry,
                    capture_session_gen, force_discontinuity, capture_elapsed,
                    session, rigs_copy, safe_rig_idx, slot_locks_copy,
                    live_cam_active, operator_mode_active, operator_view_mode,
                    observer_orbit, walkable_follow_mode, lens_settings,
                    release_live_cam, has_replay, replay_copy,
                    apply_replay_actors, scene_origin, elapsed_seconds]() {
    if (!alive || !alive->load(std::memory_order_acquire)) {
      return;
    }
    try {
      auto *ui = RE::UI::GetSingleton();
      auto *control_map = RE::ControlMap::GetSingleton();
      const std::int8_t text_entry =
          (control_map != nullptr)
              ? control_map->GetRuntimeData().textEntryCount
              : 0;
      const bool console_open = (ui != nullptr) && ui->IsMenuOpen("Console");
      typing_active_.store((text_entry > 0 || console_open),
                           std::memory_order_release);

      if (capturing_telemetry && capture_session_gen != 0ULL &&
          capture_session_gen != last_capture_gen_) {
        last_capture_gen_ = capture_session_gen;
        last_sample_elapsed_ = Timestamp::min();
        have_prev_sample_ = false;
        prev_location_id_ = 0ULL;
      }

      auto *player = RE::PlayerCharacter::GetSingleton();
      const bool in_menus_or_loading =
          (ui == nullptr) || ui->IsMenuOpen("Loading Menu") ||
          ui->IsMenuOpen("Main Menu");

      if (!in_menus_or_loading && player != nullptr &&
          player->GetParentCell() != nullptr) {
        const std::uint64_t loc_id = compute_location_id(player);
        auto *player_cell = player->GetParentCell();

        const bool active_cam =
            !rigs_copy.empty() && (live_cam_active || operator_mode_active);
        const bool need_actors = capturing_telemetry || active_cam;
        SceneFrame live_frame{};
        live_frame.timestamp = std::max(Timestamp::zero(), capture_elapsed);
        std::vector<ReplayActorMeta> meta_names;
        const RE::NiPoint3 ppos = player->GetPosition();

        if (need_actors) {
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
            const float az =
                std::isfinite(act->GetAngleZ()) ? act->GetAngleZ() : 0.0F;

            ActorState &st = live_frame.actors[live_frame.actor_count++];
            st.id = is_player ? 1ULL
                              : static_cast<std::uint64_t>(act->GetFormID());
            st.location_id = loc_id;
            st.position = Vector3{pos.x, pos.y, pos.z};
            st.orientation = skyrim_euler_to_quaternion(0.0F, 0.0F, az);
            st.discontinuity_before = discontinuity;

            const char *disp = act->GetDisplayFullName();
            meta_names.push_back(ReplayActorMeta{
                st.id, (disp != nullptr && disp[0] != '\0')
                           ? std::string{disp}
                           : (is_player ? std::string{"Player"}
                                        : std::string{"Actor"})});
          };

          bool disc = force_discontinuity;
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
              nearby.push_back(
                  ActorDistPair{npc, dx * dx + dy * dy + dz * dz});
            }
            std::sort(nearby.begin(), nearby.end(),
                      [](const ActorDistPair &a, const ActorDistPair &b) {
                        return a.dist_sq < b.dist_sq;
                      });
            for (std::size_t i = 0;
                 i < nearby.size() && live_frame.actor_count < kMaxActors;
                 ++i) {
              append_actor(nearby[i].actor, false, disc);
            }
          }

          if (capturing_telemetry && session != nullptr &&
              live_frame.actor_count > 0 &&
              (last_sample_elapsed_ == Timestamp::min() ||
               live_frame.timestamp >=
                   last_sample_elapsed_ + kMinSampleInterval)) {
            last_sample_elapsed_ = live_frame.timestamp;
            prev_location_id_ = loc_id;
            prev_player_pos_ = Vector3{ppos.x, ppos.y, ppos.z};
            have_prev_sample_ = true;
            (void)session->push_frame_from_game_thread(live_frame, meta_names);
          }
        }

        // Optional actor placement during .screplay v2 multi-cam reshoot
        if (apply_replay_actors && has_replay) {
          for (std::size_t i = 0;
               i < replay_copy.actor_count && i < kMaxActors; ++i) {
            const auto &ra = replay_copy.actors[i];
            if (ra.id <= 1ULL) {
              continue; // Keep player camera/physics clean unless explicit actor
            }
            if (!std::isfinite(ra.position.x) ||
                !std::isfinite(ra.position.y) ||
                !std::isfinite(ra.position.z) ||
                std::abs(ra.position.x) > kMaxProfileOffsetUnits ||
                std::abs(ra.position.y) > kMaxProfileOffsetUnits ||
                std::abs(ra.position.z) > kMaxProfileOffsetUnits) {
              continue;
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

        std::array<SolvedCameraPose, kMaxProfileRigs> solved_poses{};
        std::size_t solved_count = 0U;
        float active_subject_dist = 220.0F;
        WorldProjectionMatrix proj_mat{};

        auto *cam = RE::PlayerCamera::GetSingleton();
        if (active_cam && cam != nullptr) {
          const SceneFrame *solve_frame =
              has_replay ? &replay_copy : &live_frame;
          const Vector3 effective_origin =
              (scene_origin.x == 0.0F && scene_origin.y == 0.0F &&
               scene_origin.z == 0.0F)
                  ? Vector3{ppos.x, ppos.y, ppos.z}
                  : scene_origin;

          solved_count =
              std::min<std::size_t>(rigs_copy.size(), kMaxProfileRigs);
          for (std::size_t ri = 0; ri < solved_count; ++ri) {
            if (slot_locks_copy[ri].locked && slot_locks_copy[ri].world_lock) {
              SolvedCameraPose wp{};
              wp.position = slot_locks_copy[ri].locked_world_pos;
              wp.pitch_rad =
                  std::clamp(slot_locks_copy[ri].locked_pitch_rad, -1.45F, 1.45F);
              wp.yaw_rad = slot_locks_copy[ri].locked_yaw_rad;
              wp.fov_degrees =
                  std::clamp(rigs_copy[ri].fov_degrees, 10.0F, 135.0F);
              const float cp = std::cos(wp.pitch_rad);
              const float sp = std::sin(wp.pitch_rad);
              const float cy = std::cos(wp.yaw_rad);
              const float sy = std::sin(wp.yaw_rad);
              wp.look_target = Vector3{
                  wp.position.x + sy * cp * 200.0F,
                  wp.position.y + cy * cp * 200.0F,
                  wp.position.z - sp * 200.0F,
              };
              const float rad_to_deg = 180.0F / 3.14159265358979323846F;
              wp.rotation_degrees = Vector3{wp.pitch_rad * rad_to_deg, 0.0F,
                                            wp.yaw_rad * rad_to_deg};
              wp.anchor_resolved = true;
              solved_poses[ri] = wp;
            } else {
              solved_poses[ri] = solve_camera_rig_pose(
                  rigs_copy[ri], solve_frame, effective_origin, elapsed_seconds);
            }
          }

          const CameraRig &active_rig =
              rigs_copy[static_cast<std::size_t>(safe_rig_idx)];
          const SolvedCameraPose &rig_pose =
              solved_poses[static_cast<std::size_t>(safe_rig_idx)];
          {
            const float ldx = rig_pose.look_target.x - rig_pose.position.x;
            const float ldy = rig_pose.look_target.y - rig_pose.position.y;
            const float ldz = rig_pose.look_target.z - rig_pose.position.z;
            active_subject_dist = std::clamp(
                std::sqrt(ldx * ldx + ldy * ldy + ldz * ldz), 35.0F, 4000.0F);
          }

          const bool use_walkable_tp =
              walkable_follow_mode && !operator_mode_active;

          if (use_walkable_tp) {
            // Release FreeCam if active so player has normal walkable WASD
            if (we_enabled_freecam_.load(std::memory_order_acquire)) {
              if (cam->IsInFreeCameraMode()) {
                cam->ToggleFreeCameraMode(false);
              }
              we_enabled_freecam_.store(false, std::memory_order_release);
              have_smoothed_cam_ = false;
            }
            if (!cam->IsInThirdPerson()) {
              saved_world_fov_ = cam->GetRuntimeData().worldFOV;
              cam->ForceThirdPerson();
            }
            if (cam->IsInThirdPerson()) {
              if (auto *tp = static_cast<RE::ThirdPersonState *>(
                      cam->GetCameraState(RE::CameraState::kThirdPerson));
                  tp != nullptr) {
                if (!we_modified_third_person_.load(std::memory_order_acquire)) {
                  saved_tp_pos_x_ = tp->posOffsetExpected.x;
                  saved_tp_pos_y_ = tp->posOffsetExpected.y;
                  saved_tp_pos_z_ = tp->posOffsetExpected.z;
                  saved_tp_zoom_offset_ = tp->targetZoomOffset;
                  saved_world_fov_ = cam->GetRuntimeData().worldFOV;
                  we_modified_third_person_.store(true,
                                                  std::memory_order_release);
                }
                const float target_ox =
                    std::clamp(active_rig.offset.x * 0.25F, -120.0F, 120.0F);
                const float target_oz = std::clamp(
                    (active_rig.offset.z - 120.0F) * 0.45F, -35.0F, 90.0F);
                const float horiz_r =
                    std::hypot(active_rig.offset.x, active_rig.offset.y);
                const float target_zoom =
                    std::clamp((horiz_r - 180.0F) / 500.0F, -0.15F, 1.0F);
                tp->posOffsetExpected.x +=
                    (target_ox - tp->posOffsetExpected.x) * 0.15F;
                tp->posOffsetExpected.z +=
                    (target_oz - tp->posOffsetExpected.z) * 0.15F;
                tp->targetZoomOffset +=
                    (target_zoom - tp->targetZoomOffset) * 0.15F;
                cam->GetRuntimeData().worldFOV =
                    std::clamp(active_rig.fov_degrees, 10.0F, 135.0F);
              }
            }
          } else {
            restore_third_person_state(
                cam, we_modified_third_person_, saved_tp_zoom_offset_,
                saved_tp_pos_x_, saved_tp_pos_y_, saved_tp_pos_z_,
                saved_world_fov_);

            const CameraViewMode eff_view = operator_view_mode;
            const bool active_is_world_locked =
                slot_locks_copy[static_cast<std::size_t>(safe_rig_idx)].locked &&
                slot_locks_copy[static_cast<std::size_t>(safe_rig_idx)]
                    .world_lock;
            const SolvedCameraPose target_pose =
                (eff_view == CameraViewMode::third_person)
                    ? solve_third_person_observer_pose(rig_pose, observer_orbit)
                    : rig_pose;

            if (!cam->IsInFreeCameraMode()) {
              saved_world_fov_ = cam->GetRuntimeData().worldFOV;
              cam->ToggleFreeCameraMode(false);
              we_enabled_freecam_.store(true, std::memory_order_release);
            }
            if (cam->IsInFreeCameraMode()) {
              const auto now = std::chrono::steady_clock::now();
              float dt = 1.0F / 60.0F;
              if (have_smoothed_cam_) {
                dt = std::clamp(
                    std::chrono::duration<float>(now - last_cam_tick_).count(),
                    0.001F, 0.1F);
              }
              last_cam_tick_ = now;

              const float jdx = target_pose.position.x - smoothed_pos_.x;
              const float jdy = target_pose.position.y - smoothed_pos_.y;
              const float jdz = target_pose.position.z - smoothed_pos_.z;
              const bool snap =
                  !have_smoothed_cam_ ||
                  (last_cam_rig_id_ != active_rig.id) ||
                  (last_cam_view_mode_ != eff_view) ||
                  ((jdx * jdx + jdy * jdy + jdz * jdz) > 250000.0F);
              if (snap) {
                smoothed_pos_ = target_pose.position;
                smoothed_look_ = target_pose.look_target;
                smoothed_fov_ = target_pose.fov_degrees;
                last_cam_rig_id_ = active_rig.id;
                last_cam_view_mode_ = eff_view;
                have_smoothed_cam_ = true;
              } else {
                const float rate = operator_mode_active ? 18.0F : 6.0F;
                const float look_rate = operator_mode_active ? 22.0F : 9.0F;
                const float a_pos = 1.0F - std::exp(-dt * rate);
                const float a_look = 1.0F - std::exp(-dt * look_rate);
                const float a_fov = 1.0F - std::exp(-dt * 10.0F);
                auto damp = [](float cur, float tgt, float alpha) {
                  return cur + (tgt - cur) * alpha;
                };
                smoothed_pos_.x =
                    damp(smoothed_pos_.x, target_pose.position.x, a_pos);
                smoothed_pos_.y =
                    damp(smoothed_pos_.y, target_pose.position.y, a_pos);
                smoothed_pos_.z =
                    damp(smoothed_pos_.z, target_pose.position.z, a_pos);
                smoothed_look_.x =
                    damp(smoothed_look_.x, target_pose.look_target.x, a_look);
                smoothed_look_.y =
                    damp(smoothed_look_.y, target_pose.look_target.y, a_look);
                smoothed_look_.z =
                    damp(smoothed_look_.z, target_pose.look_target.z, a_look);
                smoothed_fov_ =
                    damp(smoothed_fov_, target_pose.fov_degrees, a_fov);
              }

              constexpr float kDegToRad = 3.14159265358979323846F / 180.0F;
              const float sdx = smoothed_look_.x - smoothed_pos_.x;
              const float sdy = smoothed_look_.y - smoothed_pos_.y;
              const float sdz = smoothed_look_.z - smoothed_pos_.z;
              const float shoriz = std::hypot(sdx, sdy);
              const float syaw =
                  (shoriz > 1e-3F) ? std::atan2(sdx, sdy) : target_pose.yaw_rad;
              const float spitch =
                  (shoriz > 1e-3F || std::abs(sdz) > 1e-3F)
                      ? std::atan2(-sdz, std::max(shoriz, 1e-3F))
                      : target_pose.pitch_rad;
              const bool add_rig_aim =
                  (eff_view == CameraViewMode::first_person) &&
                  !active_is_world_locked;
              const float extra_pitch =
                  add_rig_aim ? (active_rig.rotation_degrees.x * kDegToRad)
                              : 0.0F;
              const float extra_yaw =
                  add_rig_aim ? (active_rig.rotation_degrees.z * kDegToRad)
                              : 0.0F;
              const float final_pitch =
                  std::clamp(spitch + extra_pitch, -1.45F, 1.45F);
              const float final_yaw = syaw + extra_yaw;

              if (auto *free_state = static_cast<RE::FreeCameraState *>(
                      cam->GetCameraState(RE::CameraState::kFree));
                  free_state != nullptr) {
                free_state->translation = RE::NiPoint3{
                    smoothed_pos_.x, smoothed_pos_.y, smoothed_pos_.z};
                // FreeCameraState::rotation is {pitch_rad (x), yaw_rad (y)}.
                free_state->rotation =
                    RE::BSTPoint2<float>{final_pitch, final_yaw};
              }
              cam->GetRuntimeData().worldFOV =
                  std::clamp(smoothed_fov_, 10.0F, 135.0F);
            }
          }

          // Live Depth-of-Field (Focus Pull), f-Stop & Focal-Length Thin-Lens DoF
          const float active_focal_mm =
              fov_deg_to_focal_length_mm(active_rig.fov_degrees);
          const LensImageSpaceParams lp = compute_lens_imagespace_params(
              lens_settings, active_subject_dist, active_focal_mm);
          if (lp.active) {
            if (auto *ism = RE::ImageSpaceManager::GetSingleton();
                ism != nullptr) {
              auto *custom_ptr = &s_custom_is_base;
              if (!have_saved_is_override_) {
                saved_is_override_ = ism->overrideBaseData;
                have_saved_is_override_ = true;
              }
              const RE::ImageSpaceBaseData *src_data =
                  (saved_is_override_ != nullptr)
                      ? reinterpret_cast<const RE::ImageSpaceBaseData *>(
                            saved_is_override_)
                      : ism->currentBaseData;
              if (src_data != nullptr && src_data != custom_ptr) {
                *custom_ptr = *src_data;
                custom_ptr->cinematic.brightness = std::clamp(
                    custom_ptr->cinematic.brightness * lp.brightness_mult,
                    0.25F, 2.50F);
                custom_ptr->depthOfField.strength = lp.dof_strength;
                custom_ptr->depthOfField.distance = lp.dof_distance;
                custom_ptr->depthOfField.range = lp.dof_range;
                custom_ptr->depthOfField.flags |= 0x01U;
                ism->overrideBaseData = custom_ptr;
                we_overrode_imagespace_.store(true, std::memory_order_release);
              }
            }
          } else {
            restore_imagespace_override(have_saved_is_override_,
                                        saved_is_override_,
                                        we_overrode_imagespace_);
          }

          // Capture world-to-screen projection matrix for 3D camera props
          if (const auto *root_cam = RE::Main::WorldRootCamera();
              root_cam != nullptr) {
            const auto &rd1 = root_cam->GetRuntimeData();
            const auto &rd2 = root_cam->GetRuntimeData2();
            std::memcpy(proj_mat.m, rd1.worldToCam, sizeof(proj_mat.m));
            std::array<float, 4> rect_vals{};
            static_assert(sizeof(rd2.port) == sizeof(rect_vals));
            std::memcpy(rect_vals.data(), &rd2.port, sizeof(rect_vals));
            proj_mat.port_left = rect_vals[0];
            proj_mat.port_right = rect_vals[1];
            proj_mat.port_top = rect_vals[2];
            proj_mat.port_bottom = rect_vals[3];
            proj_mat.valid = true;
          }
        } else if (release_live_cam) {
          restore_imagespace_override(have_saved_is_override_,
                                      saved_is_override_,
                                      we_overrode_imagespace_);
          restore_third_person_state(
              cam, we_modified_third_person_, saved_tp_zoom_offset_,
              saved_tp_pos_x_, saved_tp_pos_y_, saved_tp_pos_z_,
              saved_world_fov_);
          if (cam != nullptr &&
              we_enabled_freecam_.load(std::memory_order_acquire)) {
            if (cam->IsInFreeCameraMode()) {
              cam->ToggleFreeCameraMode(false);
            }
            if (saved_world_fov_ >= 10.0F && saved_world_fov_ <= 140.0F) {
              cam->GetRuntimeData().worldFOV = saved_world_fov_;
            }
            have_smoothed_cam_ = false;
            we_enabled_freecam_.store(false, std::memory_order_release);
          }
        }

        if (need_actors) {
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
              we_enabled_freecam_.load(std::memory_order_acquire) &&
              (cam != nullptr && cam->IsInFreeCameraMode());
          snapshot_.third_person_follow_active =
              we_modified_third_person_.load(std::memory_order_acquire);
          snapshot_.lens_override_active =
              we_overrode_imagespace_.load(std::memory_order_acquire);
          snapshot_.active_rig_id =
              active_cam ? rigs_copy[static_cast<std::size_t>(safe_rig_idx)].id
                         : std::string{};
          snapshot_.projection = proj_mat;
          snapshot_.rig_pose_count = solved_count;
          for (std::size_t ri = 0; ri < solved_count; ++ri) {
            snapshot_.all_rig_poses[ri] = solved_poses[ri];
            snapshot_.all_rig_ids[ri] = rigs_copy[ri].id;
          }
          snapshot_.active_subject_distance = active_subject_dist;
        }
      } else if (release_live_cam) {
        restore_imagespace_override(have_saved_is_override_,
                                    saved_is_override_,
                                    we_overrode_imagespace_);
        if (auto *cam = RE::PlayerCamera::GetSingleton(); cam != nullptr) {
          restore_third_person_state(
              cam, we_modified_third_person_, saved_tp_zoom_offset_,
              saved_tp_pos_x_, saved_tp_pos_y_, saved_tp_pos_z_,
              saved_world_fov_);
          if (we_enabled_freecam_.load(std::memory_order_acquire)) {
            if (cam->IsInFreeCameraMode()) {
              cam->ToggleFreeCameraMode(false);
            }
            if (saved_world_fov_ >= 10.0F && saved_world_fov_ <= 140.0F) {
              cam->GetRuntimeData().worldFOV = saved_world_fov_;
            }
            have_smoothed_cam_ = false;
            we_enabled_freecam_.store(false, std::memory_order_release);
          }
        }
      }
      // Re-enforce ControlMap suspension every game-thread tick because
      // ToggleFreeCameraMode(false) and Skyrim menus can re-enable bits.
      apply_control_suspension(
          block_kbm_desired_.load(std::memory_order_acquire),
          have_saved_ignore_km_, saved_ignore_km_, have_saved_controls_,
          saved_enabled_controls_);
    } catch (const std::exception &err) {
      SKSE::log::warn("SkyrimSceneBridge task exception: {}", err.what());
    } catch (...) {
    }
    task_in_flight_.store(false, std::memory_order_release);
  });
}

void SkyrimSceneBridge::release_camera_now() noexcept {
  block_kbm_desired_.store(false, std::memory_order_release);
  try {
    if (!we_enabled_freecam_.load(std::memory_order_acquire) &&
        !we_modified_third_person_.load(std::memory_order_acquire) &&
        !we_overrode_imagespace_.load(std::memory_order_acquire) &&
        !have_saved_controls_ && !have_saved_ignore_km_) {
      return;
    }
    if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
      const bool did_is =
          we_overrode_imagespace_.load(std::memory_order_acquire);
      void *const saved_is = saved_is_override_;
      const bool had_saved_is = have_saved_is_override_;
      task_if->AddTask([this, alive = alive_, did_is, saved_is,
                        had_saved_is]() {
        try {
          if (!alive || !alive->load(std::memory_order_acquire)) {
            if (did_is) {
              if (auto *ism = RE::ImageSpaceManager::GetSingleton();
                  ism != nullptr) {
                ism->overrideBaseData =
                    had_saved_is
                        ? reinterpret_cast<RE::ImageSpaceBaseData *>(saved_is)
                        : nullptr;
              }
            }
            return;
          }
          restore_imagespace_override(have_saved_is_override_,
                                      saved_is_override_,
                                      we_overrode_imagespace_);
          if (auto *cam = RE::PlayerCamera::GetSingleton(); cam != nullptr) {
            restore_third_person_state(
                cam, we_modified_third_person_, saved_tp_zoom_offset_,
                saved_tp_pos_x_, saved_tp_pos_y_, saved_tp_pos_z_,
                saved_world_fov_);
            if (we_enabled_freecam_.load(std::memory_order_acquire)) {
              if (cam->IsInFreeCameraMode()) {
                cam->ToggleFreeCameraMode(false);
              }
              if (saved_world_fov_ >= 10.0F && saved_world_fov_ <= 140.0F) {
                cam->GetRuntimeData().worldFOV = saved_world_fov_;
              }
              have_smoothed_cam_ = false;
              we_enabled_freecam_.store(false, std::memory_order_release);
            }
          }
          apply_control_suspension(false, have_saved_ignore_km_,
                                   saved_ignore_km_, have_saved_controls_,
                                   saved_enabled_controls_);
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
