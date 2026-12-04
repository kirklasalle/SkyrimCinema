#include "skyrim_scene_bridge.h"
#include "skyrim_cinema/key_conflicts.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <exception>
#include <utility>
#include <vector>

namespace skyrim_cinema {
namespace {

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

void restore_first_person_fov(RE::PlayerCamera *cam,
                              std::atomic<bool> &we_modified_first_person,
                              bool &have_saved_fp_fov, float saved_fp_fov,
                              float saved_world_fov) noexcept {
  if (!we_modified_first_person.load(std::memory_order_acquire) ||
      cam == nullptr) {
    return;
  }
  if (have_saved_fp_fov && saved_fp_fov >= 10.0F && saved_fp_fov <= 140.0F) {
    cam->GetRuntimeData().firstPersonFOV = saved_fp_fov;
  }
  if (saved_world_fov >= 10.0F && saved_world_fov <= 140.0F) {
    cam->GetRuntimeData().worldFOV = saved_world_fov;
  }
  have_saved_fp_fov = false;
  we_modified_first_person.store(false, std::memory_order_release);
}

void restore_game_hud_if_hidden(RE::UI *ui,
                                std::atomic<bool> &we_hid_game_hud) noexcept {
  if (we_hid_game_hud.exchange(false, std::memory_order_acq_rel) &&
      ui != nullptr) {
    ui->ShowMenus(true);
  }
}

[[nodiscard]] bool equals_ascii_lower(const char *lhs,
                                      const char *lower_rhs) noexcept {
  if (lhs == nullptr || lower_rhs == nullptr) {
    return false;
  }
  while (*lhs != '\0' && *lower_rhs != '\0') {
    const auto c =
        static_cast<char>(std::tolower(static_cast<unsigned char>(*lhs)));
    if (c != *lower_rhs) {
      return false;
    }
    ++lhs;
    ++lower_rhs;
  }
  return *lhs == '\0' && *lower_rhs == '\0';
}

[[nodiscard]] RE::BGSSoundCategory *find_sound_category(
    RE::FormID skyrim_form_id, const char *lower_name) noexcept {
  auto *dh = RE::TESDataHandler::GetSingleton();
  if (dh == nullptr) {
    return nullptr;
  }
  const auto &cats = dh->GetFormArray<RE::BGSSoundCategory>();
  // Pass 1 (name-first for menu categories): never match root/master categories
  // where parentCategory == nullptr (e.g. AudioCategoryMaster 0x000EB803).
  if (lower_name != nullptr && lower_name[0] != '\0') {
    for (RE::BGSSoundCategory *cat : cats) {
      if (cat == nullptr || cat->parentCategory == nullptr ||
          !cat->IsMenuCategory()) {
        continue;
      }
      const char *nm = cat->GetFullName();
      if (nm != nullptr && nm[0] == '$') {
        ++nm;
      }
      if (nm != nullptr && nm[0] != '\0' && equals_ascii_lower(nm, lower_name)) {
        return cat;
      }
    }
  }
  // Pass 2 (FormID fallback for localized non-English Skyrim installs):
  // still strictly exclude any root/master category (parentCategory == nullptr).
  for (RE::BGSSoundCategory *cat : cats) {
    if (cat != nullptr && cat->parentCategory != nullptr &&
        cat->GetFormID() == skyrim_form_id) {
      return cat;
    }
  }
  return nullptr;
}

void sync_game_audio_category_mute(bool want_mute,
                                   RE::FormID skyrim_form_id,
                                   const char *lower_name,
                                   std::atomic<bool> &we_muted,
                                   float &saved_vol) noexcept {
  const bool currently_muted = we_muted.load(std::memory_order_acquire);
  if (!want_mute && !currently_muted) {
    return;
  }
  RE::BGSSoundCategory *cat = find_sound_category(skyrim_form_id, lower_name);
  if (cat == nullptr) {
    if (!want_mute) {
      we_muted.store(false, std::memory_order_release);
    }
    return;
  }
  const char *cat_name = cat->GetFullName();
  const char *display_name =
      (cat_name != nullptr && cat_name[0] != '\0')
          ? cat_name
          : ((lower_name != nullptr && lower_name[0] != '\0') ? lower_name
                                                              : "unknown");
  const auto form_id = static_cast<std::uint32_t>(cat->GetFormID());

  if (want_mute) {
    if (!currently_muted) {
      saved_vol = std::clamp(cat->volumeMult, 0.0F, 1.0F);
      const float eff_vol = std::clamp(cat->GetCategoryVolume(), 0.0F, 1.0F);
      we_muted.store(true, std::memory_order_release);
      try {
        SKSE::log::info(
            "[AudioMix] Muted '{}' (FormID=0x{:08X}, savedVolMult={:.2f}, "
            "effVol={:.2f})",
            display_name, form_id, saved_vol, eff_vol);
      } catch (...) {
      }
    }
    if (cat->volumeMult > 0.001F) {
      cat->SetCategoryVolume(0.0F);
    }
  } else {
    const float restore_vol = std::clamp(saved_vol, 0.0F, 1.0F);
    cat->SetCategoryVolume(restore_vol);
    const float eff_vol = std::clamp(cat->GetCategoryVolume(), 0.0F, 1.0F);
    we_muted.store(false, std::memory_order_release);
    try {
      SKSE::log::info(
          "[AudioMix] Restored '{}' (FormID=0x{:08X}, volMult={:.2f}, "
          "effVol={:.2f})",
          display_name, form_id, restore_vol, eff_vol);
    } catch (...) {
    }
  }
}

void apply_music_track_volume(RE::BSIMusicTrack *track, float volume,
                              std::uint32_t &handles_touched) noexcept {
  if (track == nullptr) {
    return;
  }
  const auto type = track->GetType();
  if (type == RE::BSIMusicTrack::TrackType::kSingleTrack) {
    auto *single = static_cast<RE::BGSMusicSingleTrack *>(track);
    if (single->trackHandle.soundID != RE::BSSoundHandle::kInvalidID) {
      single->trackHandle.SetVolume(volume);
      ++handles_touched;
    }
    if (single->finaleHandle.soundID != RE::BSSoundHandle::kInvalidID) {
      single->finaleHandle.SetVolume(volume);
      ++handles_touched;
    }
  } else if (type == RE::BSIMusicTrack::TrackType::kPalette) {
    auto *pal = static_cast<RE::BGSMusicPaletteTrack *>(track);
    for (auto &layer : pal->layers) {
      for (RE::BSIMusicTrack *sub : layer) {
        apply_music_track_volume(sub, volume, handles_touched);
      }
    }
  }
}

void sync_live_music_manager_mute(bool want_mute, bool &we_muted_music_mgr,
                                  void *&last_muted_music_type) noexcept {
  if (!want_mute && !we_muted_music_mgr) {
    return;
  }
  try {
    auto *mgr = RE::BSMusicManager::GetSingleton();
    if (mgr == nullptr) {
      if (!want_mute) {
        we_muted_music_mgr = false;
        last_muted_music_type = nullptr;
      }
      return;
    }

    std::vector<RE::BSIMusicType *> unique_types;
    unique_types.reserve(mgr->musicQueue.size() + 1U);
    if (mgr->current != nullptr) {
      unique_types.push_back(mgr->current);
    }
    for (RE::BSIMusicType *mt : mgr->musicQueue) {
      if (mt != nullptr &&
          std::find(unique_types.begin(), unique_types.end(), mt) ==
              unique_types.end()) {
        unique_types.push_back(mt);
      }
    }

    std::uint32_t handles_touched = 0U;
    if (want_mute) {
      for (RE::BSIMusicType *mt : unique_types) {
        mt->DoApplyDuckingAttenuation(10000U);
        for (RE::BSIMusicTrack *track : mt->tracks) {
          apply_music_track_volume(track, 0.0F, handles_touched);
        }
      }
      void *const cur_ptr = static_cast<void *>(mgr->current);
      if (!we_muted_music_mgr || cur_ptr != last_muted_music_type) {
        SKSE::log::info(
            "[AudioMix] BSMusicManager silenced active music (types={}, "
            "handles={}, current=0x{:X})",
            unique_types.size(), handles_touched,
            reinterpret_cast<std::uintptr_t>(mgr->current));
        we_muted_music_mgr = true;
        last_muted_music_type = cur_ptr;
      }
    } else {
      for (RE::BSIMusicType *mt : unique_types) {
        mt->DoClearDucking();
        for (RE::BSIMusicTrack *track : mt->tracks) {
          apply_music_track_volume(track, 1.0F, handles_touched);
        }
      }
      SKSE::log::info(
          "[AudioMix] BSMusicManager restored music (types={}, handles={})",
          unique_types.size(), handles_touched);
      we_muted_music_mgr = false;
      last_muted_music_type = nullptr;
    }
  } catch (...) {
  }
}

constexpr RE::FormID kSoundCategoryMusicFormId = 0x00071E64U;
constexpr RE::FormID kSoundCategoryVoiceFormId = 0x000876BDU;

void apply_dutch_roll_to_camera(RE::PlayerCamera *cam,
                                float roll_deg) noexcept {
  const float clamped = std::clamp(roll_deg, -45.0F, 45.0F);
  if (cam == nullptr || cam->cameraRoot == nullptr ||
      std::abs(clamped) < 0.05F) {
    return;
  }
  constexpr float kDegToRad = 3.14159265358979323846F / 180.0F;
  const float rad = clamped * kDegToRad;
  const float cr = std::cos(rad);
  const float sr = std::sin(rad);
  RE::NiMatrix3 roll_mat;
  roll_mat.entry[0][0] = cr;
  roll_mat.entry[0][2] = sr;
  roll_mat.entry[1][1] = 1.0F;
  roll_mat.entry[2][0] = -sr;
  roll_mat.entry[2][2] = cr;
  cam->cameraRoot->local.rotate = cam->cameraRoot->local.rotate * roll_mat;
  cam->cameraRoot->world.rotate = cam->cameraRoot->world.rotate * roll_mat;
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

void apply_control_action(RE::ControlMap *control_map,
                          const ControlSuspensionAction &action) noexcept {
  if (control_map == nullptr) {
    return;
  }
  if (action.bits_to_disable != 0U) {
    control_map->ToggleControls(
        static_cast<RE::UserEvents::USER_EVENT_FLAG>(action.bits_to_disable),
        false);
  }
  if (action.bits_to_enable != 0U) {
    control_map->ToggleControls(
        static_cast<RE::UserEvents::USER_EVENT_FLAG>(action.bits_to_enable),
        true);
  }
  if (action.set_ignore_kbm) {
    control_map->GetRuntimeData().ignoreKeyboardMouse = action.ignore_kbm_value;
  }
}

[[nodiscard]] bool is_gameplay_unpaused_no_menus(
    RE::UI *ui, bool console_open, std::int8_t text_entry) noexcept {
  // Never check !ui->IsShowingMenus(): Skyrim SE keeps HUD menus open in gameplay.
  const bool blocked =
      (ui == nullptr) || ui->GameIsPaused() || ui->IsApplicationMenuOpen() ||
      ui->IsItemMenuOpen() || ui->IsModalMenuOpen() ||
      ui->IsMenuOpen("Loading Menu") || ui->IsMenuOpen("Main Menu") ||
      ui->IsMenuOpen("Dialogue Menu") || ui->IsMenuOpen("Crafting Menu") ||
      ui->IsMenuOpen("Lockpicking Menu") || ui->IsMenuOpen("RaceSex Menu") ||
      ui->IsMenuOpen("Sleep/Wait Menu") || ui->IsMenuOpen("MapMenu") ||
      ui->IsMenuOpen("TweenMenu") || ui->IsMenuOpen("FavoritesMenu") ||
      ui->IsMenuOpen("Journal Menu") || ui->IsMenuOpen("Book Menu") ||
      ui->IsMenuOpen("ContainerMenu") || ui->IsMenuOpen("BarterMenu") ||
      ui->IsMenuOpen("GiftMenu") || ui->IsMenuOpen("MessageBoxMenu") ||
      console_open;
  return !blocked && (text_entry == 0);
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

void SkyrimSceneBridge::sync_controls_and_diag_on_game_thread() noexcept {
  auto *control_map = RE::ControlMap::GetSingleton();
  auto *cam = RE::PlayerCamera::GetSingleton();
  auto *ui = RE::UI::GetSingleton();

  const bool want_suspend = block_kbm_desired_.load(std::memory_order_acquire);
  const bool engine_freecam = (cam != nullptr) && cam->IsInFreeCameraMode();
  const bool console_open = (ui != nullptr) && ui->IsMenuOpen("Console");

  std::int8_t text_entry = 0;
  bool cm_valid = false;
  bool cur_ignore = false;
  std::uint32_t cur_bits = 0U;

  if (control_map != nullptr) {
    cm_valid = true;
    const auto &data = control_map->GetRuntimeData();
    text_entry = data.textEntryCount;
    cur_ignore = data.ignoreKeyboardMouse;
    cur_bits = data.enabledControls.underlying();
  }

  typing_active_.store((text_entry > 0 || console_open),
                       std::memory_order_release);
  const bool gameplay_ok =
      is_gameplay_unpaused_no_menus(ui, console_open, text_entry);

  if (control_map != nullptr) {
    if (want_suspend) {
      const ControlSuspensionAction action = plan_control_suspend(
          control_tracker_, cur_bits, cur_ignore, kSuspendControlMask,
          engine_freecam);
      apply_control_action(control_map, action);
    } else if (control_tracker_.have_saved_controls ||
               control_tracker_.have_saved_ignore_km) {
      const ControlSuspensionAction action =
          plan_control_release(control_tracker_, cur_bits, kSuspendControlMask);
      apply_control_action(control_map, action);
    } else {
      const ControlSuspensionAction action = plan_control_watchdog_heal(
          control_tracker_, cur_bits, cur_ignore, gameplay_ok, engine_freecam);
      if (action.watchdog_healed) {
        apply_control_action(control_map, action);
        watchdog_heal_count_.fetch_add(1U, std::memory_order_relaxed);
        SKSE::log::warn(
            "[InputWatchdog] Self-healed ControlMap (ignoreKBM={}, "
            "re-enabled=0x{:08X}, prevEnabled=0x{:08X}).",
            cur_ignore, action.bits_to_enable, cur_bits);
      }
    }

    const auto &after = control_map->GetRuntimeData();
    cur_ignore = after.ignoreKeyboardMouse;
    cur_bits = after.enabledControls.underlying();
    text_entry = after.textEntryCount;
  }

  const bool suspended_now = control_tracker_.have_saved_controls ||
                             control_tracker_.have_saved_ignore_km;
  controls_suspended_atomic_.store(suspended_now, std::memory_order_release);
  watchdog_verify_pending_.store(
      control_tracker_.post_release_verify_ticks > 0,
      std::memory_order_release);

  {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    snapshot_.controlmap_valid = cm_valid;
    snapshot_.controlmap_ignore_kbm = cur_ignore;
    snapshot_.controlmap_enabled_bits = cur_bits;
    snapshot_.controlmap_missing_bits =
        cm_valid ? (kSuspendControlMask & ~cur_bits) : 0U;
    snapshot_.text_entry_count = text_entry;
    snapshot_.console_open = console_open;
    snapshot_.menus_or_paused = !gameplay_ok;
    snapshot_.engine_freecam_active = engine_freecam;
    snapshot_.engine_first_person =
        (cam != nullptr) && cam->IsInFirstPerson();
    snapshot_.engine_third_person =
        (cam != nullptr) && cam->IsInThirdPerson();
    snapshot_.game_hud_hidden_by_cinema =
        we_hid_game_hud_.load(std::memory_order_relaxed);
    snapshot_.block_kbm_desired = want_suspend;
    snapshot_.controls_suspended_by_cinema = suspended_now;
    snapshot_.watchdog_heal_count =
        watchdog_heal_count_.load(std::memory_order_relaxed);
    snapshot_.manual_reset_count =
        manual_reset_count_.load(std::memory_order_relaxed);
  }
}

void SkyrimSceneBridge::set_ignore_keyboard_mouse_async(bool ignore) noexcept {
  block_kbm_desired_.store(ignore, std::memory_order_release);
  try {
    if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
      task_if->AddTask([this, alive = alive_]() {
        if (!alive || !alive->load(std::memory_order_acquire)) {
          return;
        }
        try {
          sync_controls_and_diag_on_game_thread();
        } catch (const std::exception &error) {
          SKSE::log::error("ControlMap sync error: {}", error.what());
        } catch (...) {
        }
      });
    }
  } catch (...) {
  }
}

void SkyrimSceneBridge::force_reset_controls_and_camera_async(
    const char *source) noexcept {
  block_kbm_desired_.store(false, std::memory_order_release);
  const std::string src_str =
      (source != nullptr && source[0] != '\0') ? std::string{source}
                                               : std::string{"ManualReset"};
  try {
    if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
      task_if->AddTask([this, alive = alive_, src_str]() {
        if (!alive || !alive->load(std::memory_order_acquire)) {
          return;
        }
        try {
          auto *control_map = RE::ControlMap::GetSingleton();
          auto *cam = RE::PlayerCamera::GetSingleton();
          auto *ui = RE::UI::GetSingleton();

          const bool before_freecam =
              (cam != nullptr) && cam->IsInFreeCameraMode();
          bool before_ignore = false;
          std::uint32_t before_bits = 0U;
          if (control_map != nullptr) {
            const auto &rd = control_map->GetRuntimeData();
            before_ignore = rd.ignoreKeyboardMouse;
            before_bits = rd.enabledControls.underlying();
          }

          restore_imagespace_override(have_saved_is_override_,
                                      saved_is_override_,
                                      we_overrode_imagespace_);
          restore_game_hud_if_hidden(ui, we_hid_game_hud_);
          sync_game_audio_category_mute(false, kSoundCategoryMusicFormId,
                                        "music", we_muted_game_music_,
                                        saved_music_volume_);
          sync_live_music_manager_mute(false, we_muted_music_mgr_,
                                       last_muted_music_type_);
          sync_game_audio_category_mute(false, kSoundCategoryVoiceFormId,
                                        "voice", we_muted_game_voice_,
                                        saved_voice_volume_);
          pending_pov_cmd_.store(0, std::memory_order_release);
          if (cam != nullptr) {
            restore_first_person_fov(cam, we_modified_first_person_,
                                     have_saved_fp_fov_, saved_fp_fov_,
                                     saved_world_fov_);
            restore_third_person_state(
                cam, we_modified_third_person_, saved_tp_zoom_offset_,
                saved_tp_pos_x_, saved_tp_pos_y_, saved_tp_pos_z_,
                saved_world_fov_);
            if (cam->IsInFreeCameraMode()) {
              cam->ToggleFreeCameraMode(false);
            }
            if (saved_world_fov_ >= 10.0F && saved_world_fov_ <= 140.0F) {
              cam->GetRuntimeData().worldFOV = saved_world_fov_;
            }
            have_smoothed_cam_ = false;
            we_enabled_freecam_.store(false, std::memory_order_release);
          }
          {
            std::lock_guard<std::mutex> lock(snapshot_mutex_);
            snapshot_.active_roll_deg = 0.0F;
          }

          if (control_map != nullptr) {
            const ControlSuspensionAction action = plan_control_force_reset(
                control_tracker_, before_bits, kSuspendControlMask);
            apply_control_action(control_map, action);
          }
          manual_reset_count_.fetch_add(1U, std::memory_order_relaxed);
          sync_controls_and_diag_on_game_thread();

          const bool after_freecam =
              (cam != nullptr) && cam->IsInFreeCameraMode();
          bool after_ignore = false;
          std::uint32_t after_bits = 0U;
          if (control_map != nullptr) {
            const auto &rd = control_map->GetRuntimeData();
            after_ignore = rd.ignoreKeyboardMouse;
            after_bits = rd.enabledControls.underlying();
          }
          const bool console_open =
              (ui != nullptr) && ui->IsMenuOpen("Console");
          SKSE::log::warn(
              "[InputReset] Game-thread reset (source={}, console={}) "
              "Before[ignoreKBM={}, enabled=0x{:08X}, freeCam={}] -> "
              "After[ignoreKBM={}, enabled=0x{:08X}, freeCam={}].",
              src_str, console_open, before_ignore, before_bits,
              before_freecam, after_ignore, after_bits, after_freecam);
        } catch (const std::exception &error) {
          SKSE::log::error("Force reset error: {}", error.what());
        } catch (...) {
        }
      });
    }
  } catch (...) {
  }
}

void SkyrimSceneBridge::request_diagnostics_refresh_async() noexcept {
  diag_refresh_requested_.store(true, std::memory_order_release);
  try {
    if (const auto *task_if = SKSE::GetTaskInterface(); task_if != nullptr) {
      task_if->AddTask([this, alive = alive_]() {
        if (!alive || !alive->load(std::memory_order_acquire)) {
          return;
        }
        try {
          sync_controls_and_diag_on_game_thread();
        } catch (...) {
        }
      });
    }
  } catch (...) {
  }
}

void SkyrimSceneBridge::set_dev_autoload_save(std::string save_spec) {
  std::lock_guard<std::mutex> lock(dev_autoload_mutex_);
  dev_autoload_save_ = std::move(save_spec);
  dev_autoload_pending_.store(!dev_autoload_save_.empty(),
                              std::memory_order_release);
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
    const ObserverOrbitState &observer_orbit, PlayableCameraMode camera_mode,
    bool sync_first_person_fov, bool pov_override_fov, float dutch_roll_deg,
    bool fast_damping, int one_shot_pov_cmd, bool want_hide_game_hud,
    bool want_mute_game_music, bool want_mute_game_voice,
    const LensSettings &lens_settings, bool release_live_cam,
    const SceneFrame *replay_frame_override, bool apply_replay_actors,
    const Vector3 &scene_origin, double elapsed_seconds,
    bool poll_typing_state) {
  if (one_shot_pov_cmd != 0) {
    pending_pov_cmd_.store(one_shot_pov_cmd, std::memory_order_release);
  }
  const bool have_rigs =
      (profile_rigs != nullptr && !profile_rigs->empty());
  const bool active_cam_request =
      have_rigs && (live_cam_active || operator_mode_active);
  const bool need_cleanup =
      release_live_cam &&
      (we_enabled_freecam_.load(std::memory_order_acquire) ||
       we_modified_third_person_.load(std::memory_order_acquire) ||
       we_modified_first_person_.load(std::memory_order_acquire) ||
       we_overrode_imagespace_.load(std::memory_order_acquire) ||
       we_hid_game_hud_.load(std::memory_order_acquire));
  const bool hud_state_change =
      want_hide_game_hud != we_hid_game_hud_.load(std::memory_order_acquire);
  const bool audio_state_change =
      (want_mute_game_music !=
       we_muted_game_music_.load(std::memory_order_acquire)) ||
      (want_mute_game_voice !=
       we_muted_game_voice_.load(std::memory_order_acquire));
  const bool need_work =
      capturing_telemetry || active_cam_request || need_cleanup ||
      hud_state_change || audio_state_change || want_mute_game_music ||
      want_mute_game_voice ||
      (pending_pov_cmd_.load(std::memory_order_acquire) != 0) ||
      apply_replay_actors || poll_typing_state ||
      dev_autoload_pending_.load(std::memory_order_acquire) ||
      block_kbm_desired_.load(std::memory_order_acquire) ||
      controls_suspended_atomic_.load(std::memory_order_acquire) ||
      watchdog_verify_pending_.load(std::memory_order_acquire) ||
      diag_refresh_requested_.exchange(false, std::memory_order_acq_rel);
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
                    observer_orbit, camera_mode, sync_first_person_fov,
                    pov_override_fov, dutch_roll_deg, fast_damping,
                    want_hide_game_hud, want_mute_game_music,
                    want_mute_game_voice, lens_settings, release_live_cam,
                    has_replay, replay_copy, apply_replay_actors, scene_origin,
                    elapsed_seconds]() {
    if (!alive || !alive->load(std::memory_order_acquire)) {
      return;
    }
    const auto task_t0 = std::chrono::steady_clock::now();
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

      if (dev_autoload_pending_.load(std::memory_order_acquire) &&
          ui != nullptr && ui->IsMenuOpen(RE::MainMenu::MENU_NAME) &&
          !ui->IsMenuOpen("Loading Menu")) {
        if (dev_autoload_pending_.exchange(false, std::memory_order_acq_rel)) {
          std::string save_target;
          {
            std::lock_guard<std::mutex> lock(dev_autoload_mutex_);
            save_target = dev_autoload_save_;
          }
          if (auto *mgr = RE::BGSSaveLoadManager::GetSingleton();
              mgr != nullptr && !save_target.empty()) {
            if (save_target == "most_recent") {
              const bool ok = mgr->LoadMostRecentSaveGame();
              SKSE::log::info(
                  "[DEV SCENARIO] MainMenu auto-load most_recent -> {}", ok);
            } else {
              mgr->Load(save_target.c_str(), false);
              SKSE::log::info(
                  "[DEV SCENARIO] MainMenu auto-load named save '{}'",
                  save_target);
            }
          }
        }
      }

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
        bool scanned_actors = false;
        SceneFrame live_frame{};
        live_frame.timestamp = std::max(Timestamp::zero(), capture_elapsed);
        const RE::NiPoint3 ppos = player->GetPosition();

        const auto actor_now = std::chrono::steady_clock::now();
        const bool scan_interval_ok =
            (last_actor_scan_time_ == std::chrono::steady_clock::time_point{}) ||
            (actor_now - last_actor_scan_time_) >= std::chrono::milliseconds(30);

        if (need_actors && (active_cam || scan_interval_ok)) {
          scanned_actors = true;
          last_actor_scan_time_ = actor_now;
          if (meta_scratch_.capacity() < kMaxActors) {
            meta_scratch_.reserve(kMaxActors);
          }
          meta_scratch_.clear();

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
            meta_scratch_.push_back(ReplayActorMeta{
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
            if (actor_scan_scratch_.capacity() < 256U) {
              actor_scan_scratch_.reserve(256U);
            }
            actor_scan_scratch_.clear();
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
              actor_scan_scratch_.emplace_back(
                  static_cast<void *>(npc), dx * dx + dy * dy + dz * dz);
            }
            const std::size_t top_k = std::min<std::size_t>(
                actor_scan_scratch_.size(), kMaxActors - 1U);
            if (top_k > 0U) {
              std::partial_sort(
                  actor_scan_scratch_.begin(),
                  actor_scan_scratch_.begin() +
                      static_cast<std::ptrdiff_t>(top_k),
                  actor_scan_scratch_.end(),
                  [](const std::pair<void *, float> &a,
                     const std::pair<void *, float> &b) {
                    return a.second < b.second;
                  });
              for (std::size_t i = 0;
                   i < top_k && live_frame.actor_count < kMaxActors; ++i) {
                append_actor(
                    static_cast<RE::Actor *>(actor_scan_scratch_[i].first),
                    false, disc);
              }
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
            (void)session->push_frame_from_game_thread(live_frame,
                                                       meta_scratch_);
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

          const bool want_hud_hidden =
              want_hide_game_hud && !in_menus_or_loading && !console_open;
          if (want_hud_hidden) {
            if (!we_hid_game_hud_.exchange(true, std::memory_order_acq_rel)) {
              ui->ShowMenus(false);
            }
          } else {
            restore_game_hud_if_hidden(ui, we_hid_game_hud_);
          }

          PlayableCameraMode eff_mode = camera_mode;
          if (operator_mode_active) {
            eff_mode = PlayableCameraMode::free_rig;
          } else if (active_rig.anchor == "player_pov") {
            eff_mode = PlayableCameraMode::player_pov_free;
          }
          const float effective_roll_deg = std::clamp(
              (std::abs(dutch_roll_deg) > 0.05F) ? dutch_roll_deg
                                                 : active_rig.rotation_degrees.y,
              -45.0F, 45.0F);
          const int pov_cmd =
              pending_pov_cmd_.exchange(0, std::memory_order_acq_rel);

          if (eff_mode == PlayableCameraMode::player_pov_free) {
            // Release cinema FreeCam / 3rd-person overrides so the player owns
            // F toggle, mouse-wheel zoom out, orbit spin & crane freely.
            if (we_enabled_freecam_.load(std::memory_order_acquire)) {
              if (cam->IsInFreeCameraMode()) {
                cam->ToggleFreeCameraMode(false);
              }
              we_enabled_freecam_.store(false, std::memory_order_release);
              have_smoothed_cam_ = false;
            }
            restore_third_person_state(
                cam, we_modified_third_person_, saved_tp_zoom_offset_,
                saved_tp_pos_x_, saved_tp_pos_y_, saved_tp_pos_z_,
                saved_world_fov_);

            if (pov_cmd == 1) {
              cam->ForceFirstPerson();
            } else if (pov_cmd == 2) {
              cam->ForceThirdPerson();
            }

            if (pov_override_fov) {
              if (!we_modified_first_person_.load(std::memory_order_acquire)) {
                saved_world_fov_ = cam->GetRuntimeData().worldFOV;
                saved_fp_fov_ = cam->GetRuntimeData().firstPersonFOV;
                have_saved_fp_fov_ = true;
                we_modified_first_person_.store(true,
                                                std::memory_order_release);
              }
              cam->GetRuntimeData().worldFOV =
                  std::clamp(active_rig.fov_degrees, 10.0F, 135.0F);
              if (cam->IsInFirstPerson() && sync_first_person_fov) {
                cam->GetRuntimeData().firstPersonFOV =
                    std::clamp(active_rig.fov_degrees, 55.0F, 95.0F);
              }
            } else {
              restore_first_person_fov(cam, we_modified_first_person_,
                                       have_saved_fp_fov_, saved_fp_fov_,
                                       saved_world_fov_);
            }

            if (cam->IsInFirstPerson()) {
              float best_gaze_dist = 180.0F;
              const float paz =
                  std::isfinite(player->GetAngleZ()) ? player->GetAngleZ() : 0.0F;
              const float look_vx = std::sin(paz);
              const float look_vy = std::cos(paz);
              bool found_npc = false;
              for (std::size_t ai = 1U; ai < live_frame.actor_count; ++ai) {
                const float adx = live_frame.actors[ai].position.x - ppos.x;
                const float ady = live_frame.actors[ai].position.y - ppos.y;
                const float adz = live_frame.actors[ai].position.z - ppos.z;
                const float horiz_d = std::hypot(adx, ady);
                if (horiz_d < 20.0F) {
                  continue;
                }
                const float dot = (adx * look_vx + ady * look_vy) / horiz_d;
                if (dot > 0.85F) {
                  const float d3 = std::sqrt(adx * adx + ady * ady + adz * adz);
                  if (!found_npc || d3 < best_gaze_dist) {
                    best_gaze_dist = std::clamp(d3, 35.0F, 4000.0F);
                    found_npc = true;
                  }
                }
              }
              active_subject_dist = best_gaze_dist;
            }
            apply_dutch_roll_to_camera(cam, effective_roll_deg);
          } else if (eff_mode == PlayableCameraMode::third_person_follow) {
            restore_first_person_fov(cam, we_modified_first_person_,
                                     have_saved_fp_fov_, saved_fp_fov_,
                                     saved_world_fov_);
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
            apply_dutch_roll_to_camera(cam, effective_roll_deg);
          } else {
            restore_first_person_fov(cam, we_modified_first_person_,
                                     have_saved_fp_fov_, saved_fp_fov_,
                                     saved_world_fov_);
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
                const float rate = fast_damping ? 45.0F
                                                : (operator_mode_active ? 18.0F : 6.0F);
                const float look_rate =
                    fast_damping ? 55.0F
                                 : (operator_mode_active ? 22.0F : 9.0F);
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
              float final_pitch = 0.0F;
              float final_yaw = 0.0F;
              if (target_pose.direct_orientation &&
                  eff_view == CameraViewMode::first_person &&
                  !active_is_world_locked) {
                final_pitch = std::clamp(target_pose.pitch_rad, -1.45F, 1.45F);
                final_yaw = target_pose.yaw_rad;
              } else {
                const float sdx = smoothed_look_.x - smoothed_pos_.x;
                const float sdy = smoothed_look_.y - smoothed_pos_.y;
                const float sdz = smoothed_look_.z - smoothed_pos_.z;
                const float shoriz = std::hypot(sdx, sdy);
                const float syaw = (shoriz > 1e-3F) ? std::atan2(sdx, sdy)
                                                    : target_pose.yaw_rad;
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
                final_pitch =
                    std::clamp(spitch + extra_pitch, -1.45F, 1.45F);
                final_yaw = syaw + extra_yaw;
              }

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
              apply_dutch_roll_to_camera(cam, effective_roll_deg);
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
          restore_game_hud_if_hidden(ui, we_hid_game_hud_);
          restore_first_person_fov(cam, we_modified_first_person_,
                                   have_saved_fp_fov_, saved_fp_fov_,
                                   saved_world_fov_);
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
          if (scanned_actors) {
            snapshot_.actor_count = live_frame.actor_count;
            for (std::size_t i = 0; i < kMaxActors; ++i) {
              snapshot_.actor_names[i] = (i < meta_scratch_.size())
                                             ? meta_scratch_[i].name
                                             : std::string{};
            }
          }
          snapshot_.location_id = loc_id;
          snapshot_.player_pos = Vector3{ppos.x, ppos.y, ppos.z};
          snapshot_.free_cam_active =
              we_enabled_freecam_.load(std::memory_order_acquire) &&
              (cam != nullptr && cam->IsInFreeCameraMode());
          snapshot_.third_person_follow_active =
              we_modified_third_person_.load(std::memory_order_acquire);
          snapshot_.lens_override_active =
              we_overrode_imagespace_.load(std::memory_order_acquire);
          snapshot_.active_roll_deg =
              active_cam
                  ? std::clamp((std::abs(dutch_roll_deg) > 0.05F)
                                   ? dutch_roll_deg
                                   : rigs_copy[static_cast<std::size_t>(safe_rig_idx)]
                                         .rotation_degrees.y,
                               -45.0F, 45.0F)
                  : 0.0F;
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
        restore_game_hud_if_hidden(ui, we_hid_game_hud_);
        if (auto *cam = RE::PlayerCamera::GetSingleton(); cam != nullptr) {
          restore_first_person_fov(cam, we_modified_first_person_,
                                   have_saved_fp_fov_, saved_fp_fov_,
                                   saved_world_fov_);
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
      } else {
        if (!want_hide_game_hud) {
          restore_game_hud_if_hidden(ui, we_hid_game_hud_);
        }
        const int lone_pov_cmd =
            pending_pov_cmd_.exchange(0, std::memory_order_acq_rel);
        if (lone_pov_cmd != 0) {
          if (auto *cam = RE::PlayerCamera::GetSingleton(); cam != nullptr) {
            if (lone_pov_cmd == 1) {
              cam->ForceFirstPerson();
            } else if (lone_pov_cmd == 2) {
              cam->ForceThirdPerson();
            }
          }
        }
      }
      // Synchronize Music / Voice mute toggles on the game thread every tick
      sync_game_audio_category_mute(want_mute_game_music,
                                    kSoundCategoryMusicFormId, "music",
                                    we_muted_game_music_, saved_music_volume_);
      sync_live_music_manager_mute(want_mute_game_music, we_muted_music_mgr_,
                                   last_muted_music_type_);
      sync_game_audio_category_mute(want_mute_game_voice,
                                    kSoundCategoryVoiceFormId, "voice",
                                    we_muted_game_voice_, saved_voice_volume_);
      {
        std::lock_guard<std::mutex> lock(snapshot_mutex_);
        snapshot_.game_music_muted_by_cinema =
            we_muted_game_music_.load(std::memory_order_acquire);
        snapshot_.game_voice_muted_by_cinema =
            we_muted_game_voice_.load(std::memory_order_acquire);
      }

      // Re-enforce ControlMap suspension / release / watchdog every tick
      // because ToggleFreeCameraMode(false) and Skyrim menus mutate bits.
      sync_controls_and_diag_on_game_thread();
    } catch (const std::exception &err) {
      SKSE::log::warn("SkyrimSceneBridge task exception: {}", err.what());
    } catch (...) {
    }
    const auto task_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - task_t0)
            .count());
    last_task_duration_us_.store(task_us, std::memory_order_release);
    task_in_flight_.store(false, std::memory_order_release);
  });
}

void SkyrimSceneBridge::release_camera_now() noexcept {
  block_kbm_desired_.store(false, std::memory_order_release);
  pending_pov_cmd_.store(0, std::memory_order_release);
  try {
    if (!we_enabled_freecam_.load(std::memory_order_acquire) &&
        !we_modified_third_person_.load(std::memory_order_acquire) &&
        !we_modified_first_person_.load(std::memory_order_acquire) &&
        !we_overrode_imagespace_.load(std::memory_order_acquire) &&
        !we_hid_game_hud_.load(std::memory_order_acquire) &&
        !we_muted_game_music_.load(std::memory_order_acquire) &&
        !we_muted_game_voice_.load(std::memory_order_acquire) &&
        !controls_suspended_atomic_.load(std::memory_order_acquire)) {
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
          restore_game_hud_if_hidden(RE::UI::GetSingleton(), we_hid_game_hud_);
          sync_game_audio_category_mute(false, kSoundCategoryMusicFormId,
                                        "music", we_muted_game_music_,
                                        saved_music_volume_);
          sync_live_music_manager_mute(false, we_muted_music_mgr_,
                                       last_muted_music_type_);
          sync_game_audio_category_mute(false, kSoundCategoryVoiceFormId,
                                        "voice", we_muted_game_voice_,
                                        saved_voice_volume_);
          if (auto *cam = RE::PlayerCamera::GetSingleton(); cam != nullptr) {
            restore_first_person_fov(cam, we_modified_first_person_,
                                     have_saved_fp_fov_, saved_fp_fov_,
                                     saved_world_fov_);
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
          sync_controls_and_diag_on_game_thread();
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
