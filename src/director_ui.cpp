#include "director_ui.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <shellapi.h>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <sstream>

namespace skyrim_cinema {
namespace {
constexpr std::uint64_t kEstimatedActiveBytesPerSec =
    65536ULL; // Staging telemetry rate

struct TransitionOption {
  TransitionType type;
  const char *label;
};

constexpr std::array<TransitionOption, 7> kTransitionOptions = {{
    {TransitionType::none, "Cut"},
    {TransitionType::fade_black, "Fade Black"},
    {TransitionType::fade_white, "Fade White"},
    {TransitionType::cross_dissolve, "Cross Dissolve"},
    {TransitionType::dip_black, "Dip Black"},
    {TransitionType::wipe_left, "Wipe Left"},
    {TransitionType::wipe_right, "Wipe Right"},
}};

int transition_index(TransitionType t) noexcept {
  for (int i = 0; i < static_cast<int>(kTransitionOptions.size()); ++i) {
    if (kTransitionOptions[static_cast<std::size_t>(i)].type == t) {
      return i;
    }
  }
  return 0;
}

std::string format_timecode(Timestamp time) {
  const auto total_ms = std::max<std::int64_t>(0, time.count() / 1000);
  const auto total_sec = total_ms / 1000;
  const auto minutes = total_sec / 60;
  const auto seconds = total_sec % 60;
  const auto frames = (total_ms % 1000) * 30 / 1000;
  char buf[32]{};
  std::snprintf(
      buf, sizeof(buf), "%02lld:%02lld.%02lld", static_cast<long long>(minutes),
      static_cast<long long>(seconds), static_cast<long long>(frames));
  return std::string{buf};
}

std::string path_to_utf8(const std::filesystem::path &path) {
  const auto &wide = path.native();
  if (wide.empty()) {
    return {};
  }
  const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                         static_cast<int>(wide.size()), nullptr,
                                         0, nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string utf8(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                      utf8.data(), needed, nullptr, nullptr);
  return utf8;
}

std::filesystem::path utf8_to_path(std::string_view utf8) {
  if (utf8.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring wide(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      wide.data(), needed);
  return std::filesystem::path{wide};
}

std::string current_utc_iso8601() {
  const std::time_t now = std::time(nullptr);
  std::tm utc_tm{};
  if (gmtime_s(&utc_tm, &now) != 0) {
    return "1970-01-01T00:00:00Z";
  }
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                utc_tm.tm_year + 1900, utc_tm.tm_mon + 1, utc_tm.tm_mday,
                utc_tm.tm_hour, utc_tm.tm_min, utc_tm.tm_sec);
  return std::string{buf};
}

std::string format_take_id(int number) {
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "take-%04d", number);
  return std::string{buf};
}

bool try_parse_take_number(std::string_view id, int &out_number) {
  if (id.rfind("take-", 0) != 0) {
    return false;
  }
  int value = 0;
  for (std::size_t i = 5; i < id.size(); ++i) {
    const char ch = id[i];
    if (ch < '0' || ch > '9') {
      return false;
    }
    value = value * 10 + (ch - '0');
  }
  if (value <= 0) {
    return false;
  }
  out_number = value;
  return true;
}

std::string to_lower_copy(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return out;
}

SccResult make_scc_result(bool ok, std::vector<std::string> lines) {
  SccResult res;
  res.recognized = true;
  res.ok = ok;
  res.lines = std::move(lines);
  return res;
}

ImVec4 clip_accent_color(std::string_view key) {
  std::uint32_t h = 2166136261U;
  for (const unsigned char c : key) {
    h ^= c;
    h *= 16777619U;
  }
  const float hue = static_cast<float>(h % 360U) / 360.0F;
  float r = 0.0F;
  float g = 0.0F;
  float b = 0.0F;
  ImGui::ColorConvertHSVtoRGB(hue, 0.52F, 0.58F, r, g, b);
  return ImVec4(r, g, b, 1.0F);
}

ImU32 vec4_to_u32(const ImVec4 &c, float alpha_mul = 1.0F) {
  ImVec4 mod = c;
  mod.w = std::clamp(c.w * alpha_mul, 0.0F, 1.0F);
  return ImGui::ColorConvertFloat4ToU32(mod);
}

ImVec4 severity_color(ConflictSeverity sev) {
  switch (sev) {
  case ConflictSeverity::clean:
    return ImVec4(0.38F, 0.88F, 0.48F, 1.0F);
  case ConflictSeverity::medium:
    return ImVec4(0.98F, 0.78F, 0.25F, 1.0F);
  case ConflictSeverity::high:
  case ConflictSeverity::forbidden:
  default:
    return ImVec4(0.98F, 0.30F, 0.30F, 1.0F);
  }
}
} // namespace

void DirectorUI::initialize(const std::filesystem::path &ini_path,
                            const std::filesystem::path &profiles_dir,
                            const std::filesystem::path &default_export_dir,
                            const std::filesystem::path &default_takes_dir) {
  ini_path_ = ini_path;
  profiles_dir_ = profiles_dir;
  default_export_dir_ = default_export_dir;
  default_takes_dir_ = default_takes_dir;

  settings_ = load_director_settings(ini_path_);
  if (settings_.export_config.output_folder.empty()) {
    settings_.export_config.output_folder = path_to_utf8(default_export_dir_);
  }
  if (settings_.storage_config.takes_folder.empty()) {
    settings_.storage_config.takes_folder = path_to_utf8(default_takes_dir_);
  }
  sync_text_buffers_from_settings();

  // Always persist v2 schema migration / first-run INI safely.
  try {
    save_director_settings(settings_, ini_path_);
  } catch (const std::exception &) {
    // Non-fatal if game folder is read-only.
  }

  if (game_key_bindings_.empty()) {
    game_key_bindings_ = default_skyrim_control_map();
  }
  refresh_conflict_cache();

  load_profiles();
  scan_takes_directory();
  scan_exports_directory();
  refresh_storage_status();

  preflight_conditions_.runtime_supported = true;
  preflight_conditions_.dependencies_ready = true;
  preflight_conditions_.capture_adapter_ready = true;
  preflight_conditions_.gameplay_active = true;
  preflight_conditions_.operation_in_progress = false;
  preflight_conditions_.anchors_resolved = true;
  preflight_conditions_.locations_supported = true;
  preflight_conditions_.storage_writable = true;
  preflight_conditions_.storage_budget_available =
      (storage_status_.health != StorageHealth::full);
  preflight_conditions_.buffer_ready = true;
  preflight_conditions_.camera_motion_supported = false;
  preflight_conditions_.limitations_acknowledged = true;
  preflight_conditions_.actors = {1, 2};

  select_source_take(takes_.empty() ? -1 : static_cast<int>(takes_.size()) - 1);
  sync_sequence_transport();
}

void DirectorUI::shutdown() noexcept {
  try {
    if (capture_clock_.state() == CaptureState::recording ||
        capture_clock_.state() == CaptureState::interrupted_partial) {
      std::string stop_msg;
      (void)stop_recording(false, &stop_msg);
    }
    audio_capture_.stop();
    audio_playback_.shutdown();
    replay_session_.shutdown();
    video_exporter_.shutdown();
    video_player_.shutdown();
    std::uint64_t dummy_bytes = 0;
    std::string dummy_err;
    (void)video_recorder_.stop(&dummy_bytes, &dummy_err);
  } catch (...) {
  }
}

void DirectorUI::set_game_key_bindings(std::vector<GameKeyBinding> bindings) {
  game_key_bindings_ =
      bindings.empty() ? default_skyrim_control_map() : std::move(bindings);
  refresh_conflict_cache();
}

void DirectorUI::set_controlmap_rescan_callback(
    std::function<std::vector<GameKeyBinding>()> fn) {
  rescan_controlmap_fn_ = std::move(fn);
}

void DirectorUI::refresh_conflict_cache() {
  slot_conflict_reports_.clear();
  constexpr std::array<HotkeySlot, 4> kSlots = {
      HotkeySlot::toggle, HotkeySlot::rec_start, HotkeySlot::rec_pause,
      HotkeySlot::rec_stop};
  for (const auto slot : kSlots) {
    slot_conflict_reports_.push_back(analyze_hotkey_conflict(
        slot, *hotkey_for_slot(slot), settings_, game_key_bindings_));
  }
}

void DirectorUI::load_profiles() {
  profiles_ = builtin_profiles();
  std::error_code ec;
  if (std::filesystem::is_directory(profiles_dir_, ec)) {
    for (const auto &entry :
         std::filesystem::directory_iterator(profiles_dir_, ec)) {
      if (entry.is_regular_file(ec) && entry.path().extension() == L".json") {
        try {
          auto loaded = load_profile(entry.path());
          if (!loaded.builtin) {
            profiles_.push_back(std::move(loaded));
          }
        } catch (const std::exception &) {
        }
      }
    }
  }
  if (!profiles_.empty()) {
    selected_profile_ = std::clamp(selected_profile_, 0,
                                   static_cast<int>(profiles_.size()) - 1);
    const int rig_count = static_cast<int>(
        profiles_[static_cast<std::size_t>(selected_profile_)].rigs.size());
    selected_rig_ = std::clamp(selected_rig_, 0, std::max(0, rig_count - 1));
  } else {
    selected_profile_ = 0;
    selected_rig_ = 0;
  }
}

std::filesystem::path DirectorUI::resolved_takes_dir() const {
  if (!settings_.storage_config.takes_folder.empty()) {
    auto p = utf8_to_path(settings_.storage_config.takes_folder);
    if (!p.empty()) {
      return p;
    }
  }
  return default_takes_dir_;
}

std::filesystem::path DirectorUI::resolved_export_dir() const {
  if (!settings_.export_config.output_folder.empty()) {
    auto p = utf8_to_path(settings_.export_config.output_folder);
    if (!p.empty()) {
      return p;
    }
  }
  return default_export_dir_;
}

std::filesystem::path
DirectorUI::find_mp4_for_take(std::string_view take_id) const {
  for (const auto &t : takes_) {
    if (t.id == take_id && t.has_video && !t.mp4_path.empty()) {
      return t.mp4_path;
    }
  }
  return {};
}

std::unordered_map<std::string, std::filesystem::path>
DirectorUI::build_take_mp4_map() const {
  std::unordered_map<std::string, std::filesystem::path> out;
  for (const auto &t : takes_) {
    if (t.has_video && !t.mp4_path.empty()) {
      out.emplace(t.id, t.mp4_path);
    }
  }
  return out;
}

void DirectorUI::capture_backbuffer_if_recording(ID3D11Device *device,
                                                 ID3D11DeviceContext *context,
                                                 IDXGISwapChain *swap_chain,
                                                 unsigned int backbuffer_w,
                                                 unsigned int backbuffer_h) {
  if (backbuffer_w > 0 && backbuffer_h > 0) {
    last_backbuffer_w_ = backbuffer_w;
    last_backbuffer_h_ = backbuffer_h;
  }
  if (capture_clock_.state() == CaptureState::recording && !recording_paused_) {
    video_recorder_.capture_dx11_backbuffer(device, context, swap_chain,
                                            capture_clock_.elapsed().count());
  }
}

void DirectorUI::upload_preview_texture(ID3D11Device *device,
                                        ID3D11DeviceContext *context) {
  PreviewFrameRequest req;
  if (!preview_sequence_mode_) {
    if (selected_source_take_ >= 0 &&
        selected_source_take_ < static_cast<int>(takes_.size())) {
      const auto &t = takes_[static_cast<std::size_t>(selected_source_take_)];
      if (t.has_video && !t.mp4_path.empty()) {
        const std::string cam_id = active_monitor_camera_id();
        const ExportCameraSource cam_src = resolve_camera_source(t.id, cam_id);
        req.primary_mp4 = cam_src.mp4_path;
        req.primary_time = source_transport_.playhead();
        req.primary_u0 = cam_src.u0;
        req.primary_v0 = cam_src.v0;
        req.primary_u1 = cam_src.u1;
        req.primary_v1 = cam_src.v1;
      }
    }
  } else {
    const auto samp = sequence_.sample(sequence_transport_.playhead());
    if (samp.has_value()) {
      const ExportCameraSource prim_src =
          resolve_camera_source(samp->take_id, samp->camera_id);
      req.primary_mp4 = prim_src.mp4_path;
      req.primary_time = samp->source_time;
      req.primary_u0 = prim_src.u0;
      req.primary_v0 = prim_src.v0;
      req.primary_u1 = prim_src.u1;
      req.primary_v1 = prim_src.v1;
      if (!samp->blend_partner_take_id.empty()) {
        const ExportCameraSource part_src = resolve_camera_source(
            samp->blend_partner_take_id, samp->blend_partner_camera_id);
        req.partner_mp4 = part_src.mp4_path;
        req.partner_time = samp->blend_partner_source_time;
        req.partner_u0 = part_src.u0;
        req.partner_v0 = part_src.v0;
        req.partner_u1 = part_src.u1;
        req.partner_v1 = part_src.v1;
      }
      req.transition = samp->active_transition;
      req.transition_progress = samp->transition_progress;
      req.transition_is_outgoing = samp->transition_is_outgoing;
      req.opacity = samp->opacity;
    }
  }

  video_player_.request_frame(req);
  video_player_.upload_to_dx11(device, context);
}

void DirectorUI::on_resize_buffers() noexcept {
  video_recorder_.on_resize_buffers();
  video_player_.release_dx11_resources();
}

void DirectorUI::scan_takes_directory() {
  takes_.clear();
  next_take_number_ = 1;

  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  if (!std::filesystem::exists(takes_dir, ec) || ec) {
    return;
  }

  std::vector<std::string> seen_ids;
  auto has_seen = [&](std::string_view id) {
    return std::find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end();
  };

  for (const auto &entry : std::filesystem::directory_iterator(takes_dir, ec)) {
    if (ec) {
      break;
    }
    if (!entry.is_regular_file(ec) || ec) {
      continue;
    }
    const std::string fname = entry.path().filename().string();
    static constexpr std::string_view kSuffix = ".sctake.json";
    if (fname.size() <= kSuffix.size() ||
        fname.compare(fname.size() - kSuffix.size(), kSuffix.size(), kSuffix) !=
            0) {
      continue;
    }
    try {
      std::ifstream in(entry.path(), std::ios::binary);
      if (!in) {
        continue;
      }
      const nlohmann::json doc = nlohmann::json::parse(in);
      TakeRecord rec;
      rec.id = doc.value("id", fname.substr(0, fname.size() - kSuffix.size()));
      rec.label = doc.value("label", "");
      rec.profile_name = doc.value("profile", "Dialogue coverage");
      rec.profile_id = doc.value("profile_id", "");
      rec.primary_camera_id = doc.value("primary_camera_id", "wide");
      rec.mode = doc.value("mode", "timed");
      rec.status = doc.value("status", "COMPLETE");
      rec.created_utc = doc.value("created_utc", "");
      rec.duration_seconds = doc.value("duration_seconds", 0.0);
      rec.byte_size = doc.value(
          "byte_size", static_cast<std::uint64_t>(entry.file_size(ec)));
      rec.manifest_path = entry.path();

      if (doc.contains("angle_mp4s") && doc["angle_mp4s"].is_object()) {
        for (const auto &[cam_id, rel_name] : doc["angle_mp4s"].items()) {
          if (rel_name.is_string()) {
            const auto ang_path = takes_dir / rel_name.get<std::string>();
            if (std::filesystem::exists(ang_path, ec) && !ec) {
              rec.angle_mp4s.emplace(cam_id, ang_path);
            }
          }
        }
      }

      const std::filesystem::path candidate_replay =
          takes_dir / (rec.id + ".screplay");
      if (std::filesystem::exists(candidate_replay, ec) && !ec) {
        rec.replay_path = candidate_replay;
        ReplayFileHeader rhdr;
        if (probe_screplay_header(candidate_replay, rhdr) ==
            ReplayReadStatus::ok) {
          rec.has_screplay_v2 = true;
          rec.replay_frame_count = rhdr.frame_count;
          if (rec.profile_id.empty()) {
            rec.profile_id = rhdr.profile_id;
          }
          if (!rhdr.primary_camera_id.empty()) {
            rec.primary_camera_id = rhdr.primary_camera_id;
          }
        }
      }

      const std::string mp4_name = doc.value("mp4_file", rec.id + ".mp4");
      const std::filesystem::path candidate_mp4 = takes_dir / mp4_name;
      if (std::filesystem::exists(candidate_mp4, ec) && !ec) {
        const Mp4Metadata meta = probe_mp4_metadata(candidate_mp4);
        if (meta.valid) {
          rec.has_video = true;
          rec.has_audio = meta.has_audio;
          rec.mp4_path = candidate_mp4;
          rec.video_width = meta.width;
          rec.video_height = meta.height;
          rec.video_fps = meta.fps;
          rec.duration_seconds =
              std::max(rec.duration_seconds, meta.duration_seconds);
          rec.byte_size = std::max(rec.byte_size, meta.byte_size);
          if (rec.has_audio) {
            rec.waveform_peaks =
                extract_mp4_waveform_peaks(candidate_mp4, 96ULL);
          }
          if (!rec.primary_camera_id.empty()) {
            rec.angle_mp4s.try_emplace(rec.primary_camera_id, candidate_mp4);
          }
        }
      }

      // Auto-discover sibling angle files `<take-id>__<cam-id>.mp4`
      const std::string angle_prefix = rec.id + "__";
      for (const auto &ang_entry :
           std::filesystem::directory_iterator(takes_dir, ec)) {
        if (ec || !ang_entry.is_regular_file(ec)) {
          continue;
        }
        if (to_lower_copy(ang_entry.path().extension().string()) != ".mp4") {
          continue;
        }
        const std::string stem = ang_entry.path().stem().string();
        if (stem.rfind(angle_prefix, 0) == 0 &&
            stem.size() > angle_prefix.size()) {
          const std::string cam_id = stem.substr(angle_prefix.size());
          if (is_valid_identifier(cam_id)) {
            rec.angle_mp4s.try_emplace(cam_id, ang_entry.path());
          }
        }
      }

      int parsed_num = 0;
      if (try_parse_take_number(rec.id, parsed_num) &&
          parsed_num >= next_take_number_) {
        next_take_number_ = parsed_num + 1;
      }
      seen_ids.push_back(rec.id);
      takes_.push_back(std::move(rec));
    } catch (const std::exception &) {
    }
  }

  // Also discover standalone `.mp4` files dropped directly into TakesFolder.
  for (const auto &entry : std::filesystem::directory_iterator(takes_dir, ec)) {
    if (ec) {
      break;
    }
    if (!entry.is_regular_file(ec) || ec) {
      continue;
    }
    const auto ext = to_lower_copy(entry.path().extension().string());
    if (ext != ".mp4") {
      continue;
    }
    const std::string stem = entry.path().stem().string();
    if (stem.find("__") != std::string::npos) {
      continue;
    }
    if (!is_valid_identifier(stem) || has_seen(stem)) {
      continue;
    }
    const Mp4Metadata meta = probe_mp4_metadata(entry.path());
    if (!meta.valid) {
      continue;
    }
    TakeRecord rec;
    rec.id = stem;
    rec.label = "Imported MP4";
    rec.profile_name = "External MP4";
    rec.mode = "video";
    rec.status = "COMPLETE";
    rec.duration_seconds = std::max(1.0, meta.duration_seconds);
    rec.byte_size = meta.byte_size;
    rec.mp4_path = entry.path();
    rec.video_width = meta.width;
    rec.video_height = meta.height;
    rec.video_fps = meta.fps;
    rec.has_video = true;
    rec.has_audio = meta.has_audio;
    if (rec.has_audio) {
      rec.waveform_peaks = extract_mp4_waveform_peaks(entry.path(), 96ULL);
    }
    seen_ids.push_back(rec.id);
    takes_.push_back(std::move(rec));
  }

  std::sort(
      takes_.begin(), takes_.end(),
      [](const TakeRecord &a, const TakeRecord &b) { return a.id < b.id; });
  if (selected_source_take_ >= static_cast<int>(takes_.size())) {
    selected_source_take_ =
        takes_.empty() ? -1 : static_cast<int>(takes_.size()) - 1;
  }
}

void DirectorUI::refresh_storage_status() {
  const auto takes_dir = resolved_takes_dir();
  StorageStatus live = query_live_storage_status(
      takes_dir, settings_.storage_config.max_storage_gb,
      settings_.storage_config.min_free_disk_gb);

  if (capture_clock_.state() == CaptureState::recording &&
      active_take_bytes_ > 0) {
    const std::uint64_t effective_used =
        live.used_by_takes_bytes + active_take_bytes_;
    const std::uint64_t effective_free =
        (live.free_disk_bytes > active_take_bytes_)
            ? (live.free_disk_bytes - active_take_bytes_)
            : 0ULL;
    live = evaluate_storage_budget(
        effective_used, live.take_count,
        settings_.storage_config.max_storage_gb, effective_free,
        settings_.storage_config.min_free_disk_gb, live.disk_query_ok);
  }

  storage_status_ = std::move(live);
  preflight_conditions_.storage_budget_available =
      (storage_status_.health != StorageHealth::full);
  if (storage_status_.health != StorageHealth::full) {
    full_alert_latched_ = false;
  }
}

void DirectorUI::show_hud_toast(std::string message, double duration_seconds) {
  hud_toast_ = std::move(message);
  hud_toast_timer_ = std::max(0.5, duration_seconds);
}

bool DirectorUI::start_recording(std::string_view label,
                                 std::string *out_message) {
  refresh_storage_status();

  if (capture_clock_.state() == CaptureState::recording) {
    std::string msg = "Already recording '" + active_take_id_ + "'. Press " +
                      format_hotkey(settings_.rec_stop_hotkey) +
                      " to stop first.";
    status_banner_ = msg;
    show_hud_toast(msg, 3.0);
    if (out_message) {
      *out_message = std::move(msg);
    }
    return false;
  }

  if (storage_status_.health == StorageHealth::full) {
    full_alert_latched_ = true;
    std::string msg =
        "[STORAGE FULL] Cannot start recording: " + storage_status_.reason;
    status_banner_ = msg;
    show_hud_toast("STORAGE FULL! Free space or raise storage cap.", 5.0);
    spdlog::warn("Start recording blocked: {}", msg);
    if (out_message) {
      *out_message = std::move(msg);
    }
    return false;
  }

  if (profiles_.empty()) {
    std::string msg = "Cannot start recording: no camera profiles loaded.";
    status_banner_ = msg;
    if (out_message) {
      *out_message = std::move(msg);
    }
    return false;
  }

  const auto &current_profile =
      profiles_[static_cast<std::size_t>(selected_profile_)];
  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  std::filesystem::create_directories(takes_dir, ec);
  preflight_conditions_.storage_writable = !ec;
  preflight_conditions_.operation_in_progress = false;
  preflight_conditions_.storage_budget_available =
      (storage_status_.health != StorageHealth::full);

  const auto report = run_preflight(current_profile, preflight_conditions_);
  if (!report.ready()) {
    std::string msg =
        report.errors.empty() ? "Preflight failed." : report.errors.front();
    status_banner_ = "[BLOCKED] " + msg;
    show_hud_toast("Rec Blocked: " + msg, 4.0);
    spdlog::warn("Start recording preflight blocked: {}", msg);
    if (out_message) {
      *out_message = status_banner_;
    }
    return false;
  }

  try {
    capture_clock_.start(report, recording_mode_);
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Cannot start recording: "} + error.what();
    if (out_message) {
      *out_message = status_banner_;
    }
    return false;
  }

  recording_paused_ = false;
  reshoot_angle_active_ = false;
  reshoot_replay_actors_ = false;
  active_take_id_ = format_take_id(next_take_number_++);
  active_take_label_ =
      label.empty() ? std::string{take_label_buf_} : std::string{label};
  active_take_mp4_ = takes_dir / (active_take_id_ + ".mp4");
  active_take_bytes_ = 2048ULL;
  active_take_partial_sec_ = 0.0;
  preflight_conditions_.operation_in_progress = true;

  const std::string primary_cam_id = active_monitor_camera_id();

  VideoRecorderConfig rcfg;
  if (capture_res_preset_ == 2) {
    rcfg.target_width =
        std::min<int>(static_cast<int>(last_backbuffer_w_), 1280);
    rcfg.target_height =
        std::min<int>(static_cast<int>(last_backbuffer_h_), 720);
  } else if (capture_res_preset_ == 1) {
    rcfg.target_width =
        std::min<int>(static_cast<int>(last_backbuffer_w_), 1920);
    rcfg.target_height =
        std::min<int>(static_cast<int>(last_backbuffer_h_), 1080);
  } else {
    rcfg.target_width = static_cast<int>(last_backbuffer_w_);
    rcfg.target_height = static_cast<int>(last_backbuffer_h_);
  }
  rcfg.fps = (settings_.export_config.fps == 60) ? 60 : 30;
  rcfg.bitrate_bps =
      (settings_.export_config.preset == QualityPreset::fast_preview)
          ? 8'000'000U
          : ((settings_.export_config.preset == QualityPreset::high_quality)
                 ? 30'000'000U
                 : 16'000'000U);
  rcfg.enable_audio = settings_.export_config.include_game_audio;

  std::string rec_err;
  if (!video_recorder_.start(active_take_mp4_, rcfg, &rec_err)) {
    capture_clock_.stop();
    capture_clock_.acknowledge_finalized();
    preflight_conditions_.operation_in_progress = false;
    --next_take_number_;
    active_take_id_.clear();
    active_take_mp4_.clear();
    std::string msg = "Video encoder start failed: " + rec_err;
    status_banner_ = "[BLOCKED] " + msg;
    show_hud_toast("MP4 Recorder failed: " + rec_err, 4.5);
    spdlog::error("{}", msg);
    if (out_message) {
      *out_message = status_banner_;
    }
    return false;
  }

  replay_session_.start(active_take_id_, current_profile.id, primary_cam_id);

  bool audio_started = false;
  if (rcfg.enable_audio && video_recorder_.stats().audio_enabled) {
    std::string audio_err;
    audio_started = audio_capture_.start(
        0U,
        [this](const std::int16_t *interleaved_pcm, std::size_t frame_count) {
          (void)video_recorder_.push_audio_pcm(interleaved_pcm, frame_count,
                                               true);
        },
        &audio_err);
    if (!audio_started) {
      spdlog::warn("Game-only WASAPI audio capture unavailable (continuing "
                   "video-only): {}",
                   audio_err);
    }
  }

  std::string msg =
      "Recording MP4 started: " + active_take_id_ + " (" +
      std::to_string(video_recorder_.config().target_width) + "x" +
      std::to_string(video_recorder_.config().target_height) + " @ " +
      std::to_string(video_recorder_.config().fps) + "fps" +
      (audio_started ? " + Game Audio)" : ")");
  status_banner_ = msg;
  show_hud_toast(msg, 3.0);
  spdlog::info(
      "Take MP4 started: id={}, file='{}', {}x{} @ {}fps, audio={}, "
      "remaining_budget={}",
      active_take_id_, path_to_utf8(active_take_mp4_),
      video_recorder_.config().target_width,
      video_recorder_.config().target_height, video_recorder_.config().fps,
      audio_started,
      format_bytes_human(storage_status_.remaining_budget_bytes));
  if (out_message) {
    *out_message = std::move(msg);
  }
  return true;
}

bool DirectorUI::toggle_recording_pause(std::string *out_message) {
  if (capture_clock_.state() != CaptureState::recording) {
    std::string msg = "No active recording to pause or resume.";
    status_banner_ = msg;
    show_hud_toast(msg, 2.5);
    if (out_message) {
      *out_message = std::move(msg);
    }
    return false;
  }
  recording_paused_ = !recording_paused_;
  audio_capture_.set_paused(recording_paused_);
  std::string msg =
      (recording_paused_ ? "Recording PAUSED: " : "Recording RESUMED: ") +
      active_take_id_;
  status_banner_ = msg;
  show_hud_toast(msg, 2.5);
  spdlog::info("Take pause toggled: id={}, paused={}", active_take_id_,
               recording_paused_);
  if (out_message) {
    *out_message = std::move(msg);
  }
  return true;
}

bool DirectorUI::stop_recording(bool interrupted_full,
                                std::string *out_message) {
  if (capture_clock_.state() == CaptureState::idle) {
    std::string msg = "No active recording to stop.";
    status_banner_ = msg;
    if (out_message) {
      *out_message = std::move(msg);
    }
    return false;
  }

  const double elapsed_seconds =
      static_cast<double>(capture_clock_.elapsed().count()) / 1'000'000.0;

  try {
    if (capture_clock_.state() == CaptureState::recording) {
      if (interrupted_full) {
        capture_clock_.interrupt_partial();
      } else {
        capture_clock_.stop();
      }
    }
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Stop failed: "} + error.what();
    if (out_message) {
      *out_message = status_banner_;
    }
    return false;
  }

  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  std::filesystem::create_directories(takes_dir, ec);

  const std::string status_str =
      (capture_clock_.state() == CaptureState::interrupted_partial ||
       interrupted_full)
          ? "PARTIAL (STORAGE FULL)"
          : "COMPLETE";
  const std::string profile_name =
      profiles_.empty()
          ? std::string{"Unknown"}
          : profiles_[static_cast<std::size_t>(selected_profile_)].name;
  const std::string profile_id =
      profiles_.empty()
          ? std::string{}
          : profiles_[static_cast<std::size_t>(selected_profile_)].id;
  const std::string primary_cam_id = active_monitor_camera_id();
  const std::string mode_str =
      (recording_mode_ == RecordingMode::rolling) ? "rolling" : "timed";

  audio_capture_.stop();

  std::uint64_t mp4_bytes = 0;
  std::string rec_stop_err;
  const auto rec_stats_before_stop = video_recorder_.stats();
  const bool rec_stop_ok = video_recorder_.stop(&mp4_bytes, &rec_stop_err);
  const auto rec_stats_after_stop = video_recorder_.stats();
  const std::uint64_t frames_encoded =
      std::max(rec_stats_before_stop.frames_encoded,
               rec_stats_after_stop.frames_encoded);
  const std::uint64_t frames_dropped =
      std::max(rec_stats_before_stop.frames_dropped,
               rec_stats_after_stop.frames_dropped);
  const std::uint64_t audio_frames_encoded =
      std::max(rec_stats_before_stop.audio_frames_encoded,
               rec_stats_after_stop.audio_frames_encoded);
  if (!rec_stop_ok && !rec_stop_err.empty()) {
    spdlog::warn("VideoRecorder stop reported warning for {}: {}",
                 active_take_id_, rec_stop_err);
  }

  // Dedicated Track C multi-camera 3D angle pass branch: attach `<master>__<cam>.mp4`
  // directly to the master take instead of registering a separate take row.
  if (reshoot_angle_active_) {
    replay_session_.shutdown();
    capture_clock_.acknowledge_finalized();
    recording_paused_ = false;
    active_take_bytes_ = 0;
    active_take_partial_sec_ = 0.0;
    preflight_conditions_.operation_in_progress = false;
    live_camera_preview_ = false;

    const std::string master_id = reshoot_master_take_id_;
    const std::string cam_id = reshoot_target_camera_id_;
    const std::filesystem::path pass_mp4 = active_take_mp4_;
    reshoot_angle_active_ = false;
    reshoot_replay_actors_ = false;
    reshoot_master_take_id_.clear();
    reshoot_target_camera_id_.clear();
    reshoot_target_duration_sec_ = 0.0;

    int master_idx = -1;
    for (int i = 0; i < static_cast<int>(takes_.size()); ++i) {
      if (takes_[static_cast<std::size_t>(i)].id == master_id) {
        master_idx = i;
        break;
      }
    }
    if (master_idx >= 0 && mp4_bytes > 0 &&
        std::filesystem::exists(pass_mp4, ec)) {
      takes_[static_cast<std::size_t>(master_idx)]
          .angle_mp4s[cam_id] = pass_mp4;
      (void)persist_take_manifest(master_idx);
    }

    refresh_storage_status();
    std::string msg = "Saved 3D camera pass '" + cam_id + "' for " +
                      master_id + " (" + format_bytes_human(mp4_bytes) + ").";
    active_take_id_.clear();
    active_take_label_.clear();
    active_take_mp4_.clear();
    status_banner_ = msg;
    show_hud_toast(msg, 4.0);
    spdlog::info("{}", msg);
    if (out_message) {
      *out_message = std::move(msg);
    }
    return true;
  }

  const std::filesystem::path manifest_path =
      takes_dir / (active_take_id_ + ".sctake.json");
  const std::filesystem::path replay_path =
      takes_dir / (active_take_id_ + ".screplay");

  Mp4Metadata mp4_meta;
  if (!active_take_mp4_.empty() && mp4_bytes > 0) {
    mp4_meta = probe_mp4_metadata(active_take_mp4_);
  }
  spdlog::info(
      "Recording telemetry for {}: frames_encoded={}, frames_dropped={}, "
      "has_audio={}, audio_frames_encoded={}, mp4_bytes={}",
      active_take_id_, frames_encoded, frames_dropped, mp4_meta.has_audio,
      audio_frames_encoded, mp4_bytes);
  const double final_dur = std::max(elapsed_seconds, mp4_meta.duration_seconds);

  std::uint64_t total_written_bytes = 0;
  std::uint64_t replay_frame_count = 0;
  bool write_ok = true;

  try {
    std::string replay_err;
    if (!replay_session_.stop_and_write(replay_path, &replay_frame_count,
                                         &replay_err)) {
      spdlog::warn("Replay v2 write failed for {}: {}", active_take_id_,
                   replay_err);
      write_ok = false;
    }

    if (write_ok) {
      std::uint64_t replay_size = 0;
      if (std::filesystem::exists(replay_path, ec)) {
        replay_size = static_cast<std::uint64_t>(
            std::filesystem::file_size(replay_path, ec));
      }

      nlohmann::json angle_obj = nlohmann::json::object();
      if (!active_take_mp4_.empty() && !primary_cam_id.empty()) {
        angle_obj[primary_cam_id] = active_take_mp4_.filename().string();
      }

      nlohmann::json doc = {
          {"id", active_take_id_},
          {"label", active_take_label_},
          {"profile", profile_name},
          {"profile_id", profile_id},
          {"primary_camera_id", primary_cam_id},
          {"mode", mode_str},
          {"status", status_str},
          {"created_utc", current_utc_iso8601()},
          {"duration_seconds", final_dur},
          {"mp4_file", active_take_mp4_.filename().string()},
          {"video_width", mp4_meta.width},
          {"video_height", mp4_meta.height},
          {"video_fps", mp4_meta.fps},
          {"has_audio", mp4_meta.has_audio},
          {"replay_frame_count", replay_frame_count},
          {"angle_mp4s", angle_obj},
          {"byte_size", replay_size + mp4_bytes},
      };
      const std::string serialized = doc.dump(2) + "\n";
      std::ofstream json_out(manifest_path, std::ios::binary | std::ios::trunc);
      if (!json_out) {
        write_ok = false;
      } else {
        json_out.write(serialized.data(),
                       static_cast<std::streamsize>(serialized.size()));
        json_out.flush();
        if (!json_out) {
          write_ok = false;
        } else {
          total_written_bytes = replay_size + mp4_bytes +
                                static_cast<std::uint64_t>(serialized.size());
        }
      }
    }
  } catch (const std::exception &) {
    write_ok = false;
  }

  if (write_ok) {
    capture_clock_.acknowledge_finalized();

    TakeRecord rec;
    rec.id = active_take_id_;
    rec.label = active_take_label_;
    rec.profile_name = profile_name;
    rec.profile_id = profile_id;
    rec.primary_camera_id = primary_cam_id;
    rec.mode = mode_str;
    rec.status = status_str;
    rec.created_utc = current_utc_iso8601();
    rec.duration_seconds = final_dur;
    rec.byte_size = total_written_bytes;
    rec.manifest_path = manifest_path;
    rec.mp4_path = active_take_mp4_;
    rec.replay_path = replay_path;
    rec.has_screplay_v2 = true;
    rec.replay_frame_count = replay_frame_count;
    rec.video_width = mp4_meta.width;
    rec.video_height = mp4_meta.height;
    rec.video_fps = mp4_meta.fps;
    rec.has_video = mp4_meta.valid;
    rec.has_audio = mp4_meta.has_audio;
    if (!active_take_mp4_.empty() && !primary_cam_id.empty()) {
      rec.angle_mp4s[primary_cam_id] = active_take_mp4_;
    }
    if (rec.has_audio) {
      rec.waveform_peaks = extract_mp4_waveform_peaks(active_take_mp4_, 96ULL);
    }
    takes_.push_back(std::move(rec));
    select_source_take(static_cast<int>(takes_.size()) - 1);
  } else {
    capture_clock_.fail_finalization();
    capture_clock_.reset_after_failure();
  }

  live_camera_preview_ = false;

  recording_paused_ = false;
  active_take_bytes_ = 0;
  active_take_partial_sec_ = 0.0;
  preflight_conditions_.operation_in_progress = false;
  refresh_storage_status();

  std::string msg;
  if (!write_ok) {
    msg = "Recording stopped cleanly, but manifest write failed for " +
          active_take_id_ + ".";
    spdlog::error("{}", msg);
  } else if (interrupted_full) {
    full_alert_latched_ = true;
    msg = "[STORAGE FULL] Auto-stopped " + active_take_id_ + " (" +
          format_timecode(
              Timestamp{static_cast<std::int64_t>(final_dur * 1'000'000.0)}) +
          ") as PARTIAL (STORAGE FULL).";
    spdlog::warn("{}", msg);
  } else {
    msg = "Saved take " + active_take_id_ + " (" +
          format_timecode(
              Timestamp{static_cast<std::int64_t>(final_dur * 1'000'000.0)}) +
          ", " + format_bytes_human(total_written_bytes) +
          (mp4_meta.valid ? (mp4_meta.has_audio ? ", H.264+AAC MP4)" : ", H.264 MP4)")
                          : ")");
    spdlog::info("{}", msg);
  }

  active_take_id_.clear();
  active_take_label_.clear();
  active_take_mp4_.clear();
  status_banner_ = msg;
  show_hud_toast(interrupted_full ? "STORAGE FULL! Partial take saved." : msg,
                 interrupted_full ? 6.0 : 3.5);
  if (out_message) {
    *out_message = std::move(msg);
  }
  return write_ok;
}

std::size_t DirectorUI::count_sequence_clips_for_take(
    std::string_view take_id) const noexcept {
  std::size_t count = 0;
  for (const auto &clip : sequence_.clips()) {
    if (clip.take_id == take_id) {
      ++count;
    }
  }
  return count;
}

bool DirectorUI::persist_take_manifest(int take_index) {
  if (take_index < 0 || take_index >= static_cast<int>(takes_.size())) {
    return false;
  }
  TakeRecord &target = takes_[static_cast<std::size_t>(take_index)];
  const auto takes_dir = resolved_takes_dir();
  const std::filesystem::path manifest_path =
      target.manifest_path.empty() ? (takes_dir / (target.id + ".sctake.json"))
                                   : target.manifest_path;
  try {
    nlohmann::json doc;
    std::error_code ec;
    if (std::filesystem::exists(manifest_path, ec) && !ec) {
      std::ifstream in(manifest_path, std::ios::binary);
      if (in) {
        doc = nlohmann::json::parse(in, nullptr, false);
        if (doc.is_discarded()) {
          doc = nlohmann::json::object();
        }
      }
    }
    if (!doc.is_object()) {
      doc = nlohmann::json::object();
    }
    doc["id"] = target.id;
    doc["label"] = target.label;
    doc["profile"] = target.profile_name;
    doc["profile_id"] = target.profile_id;
    doc["primary_camera_id"] = target.primary_camera_id;
    doc["mode"] = target.mode;
    doc["status"] = target.status;
    doc["created_utc"] = target.created_utc.empty() ? current_utc_iso8601()
                                                    : target.created_utc;
    doc["duration_seconds"] = target.duration_seconds;
    doc["byte_size"] = target.byte_size;
    if (!target.mp4_path.empty()) {
      doc["mp4_file"] = target.mp4_path.filename().string();
    }
    doc["video_width"] = target.video_width;
    doc["video_height"] = target.video_height;
    doc["video_fps"] = target.video_fps;
    doc["has_audio"] = target.has_audio;
    doc["replay_frame_count"] = target.replay_frame_count;
    nlohmann::json angle_obj = nlohmann::json::object();
    for (const auto &[cid, apath] : target.angle_mp4s) {
      if (!cid.empty() && !apath.empty()) {
        angle_obj[cid] = apath.filename().string();
      }
    }
    doc["angle_mp4s"] = angle_obj;

    std::filesystem::create_directories(manifest_path.parent_path(), ec);
    std::ofstream out(manifest_path, std::ios::binary | std::ios::trunc);
    if (!out) {
      return false;
    }
    const std::string serialized = doc.dump(2) + "\n";
    out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    out.flush();
    if (!out) {
      return false;
    }
    target.manifest_path = manifest_path;
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

void DirectorUI::load_replay_for_take(int take_index) {
  if (take_index < 0 || take_index >= static_cast<int>(takes_.size())) {
    loaded_replay_take_id_.clear();
    loaded_replay_buffer_.reset();
    return;
  }
  const auto &t = takes_[static_cast<std::size_t>(take_index)];
  if (loaded_replay_take_id_ == t.id) {
    return;
  }
  loaded_replay_take_id_ = t.id;
  loaded_replay_buffer_.reset();
  loaded_replay_header_ = ReplayFileHeader{};
  if (!t.replay_path.empty() && t.has_screplay_v2) {
    (void)read_screplay_v2(t.replay_path, loaded_replay_header_,
                           loaded_replay_buffer_, nullptr);
  }
}

void DirectorUI::link_take_to_camera_angle(
    int master_take_index, std::string_view camera_id,
    const std::filesystem::path &mp4_path) {
  if (master_take_index < 0 ||
      master_take_index >= static_cast<int>(takes_.size()) ||
      camera_id.empty() || mp4_path.empty()) {
    return;
  }
  auto &master = takes_[static_cast<std::size_t>(master_take_index)];
  master.angle_mp4s[std::string{camera_id}] = mp4_path;
  (void)persist_take_manifest(master_take_index);
  status_banner_ = "Linked camera '" + std::string{camera_id} + "' to '" +
                   mp4_path.filename().string() + "'.";
}

bool DirectorUI::start_angle_pass_recording(std::string_view master_take_id,
                                            std::string_view camera_id,
                                            bool replay_actors) {
  refresh_storage_status();
  if (capture_clock_.state() == CaptureState::recording) {
    status_banner_ = "Finish or stop the current recording first.";
    return false;
  }
  if (storage_status_.health == StorageHealth::full || profiles_.empty()) {
    status_banner_ = "Cannot start 3D camera pass: storage full or no profile.";
    return false;
  }
  int master_idx = -1;
  for (int i = 0; i < static_cast<int>(takes_.size()); ++i) {
    if (takes_[static_cast<std::size_t>(i)].id == master_take_id) {
      master_idx = i;
      break;
    }
  }
  if (master_idx < 0) {
    status_banner_ = "Select a recorded take in Media Bin to shoot a 3D angle pass.";
    return false;
  }
  load_replay_for_take(master_idx);

  const auto &current_profile =
      profiles_[static_cast<std::size_t>(selected_profile_)];
  for (int r = 0; r < static_cast<int>(current_profile.rigs.size()); ++r) {
    if (current_profile.rigs[static_cast<std::size_t>(r)].id == camera_id) {
      selected_rig_ = r;
      break;
    }
  }

  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  std::filesystem::create_directories(takes_dir, ec);
  preflight_conditions_.storage_writable = !ec;
  preflight_conditions_.operation_in_progress = false;
  const auto report = run_preflight(current_profile, preflight_conditions_);
  if (!report.ready()) {
    status_banner_ = "[BLOCKED] Preflight failed for 3D camera pass.";
    return false;
  }

  try {
    capture_clock_.start(report, RecordingMode::timed);
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Cannot start 3D angle pass: "} + error.what();
    return false;
  }

  recording_paused_ = false;
  reshoot_angle_active_ = true;
  reshoot_replay_actors_ = replay_actors;
  reshoot_master_take_id_ = std::string{master_take_id};
  reshoot_target_camera_id_ = std::string{camera_id};
  reshoot_target_duration_sec_ =
      takes_[static_cast<std::size_t>(master_idx)].has_screplay_v2
          ? takes_[static_cast<std::size_t>(master_idx)].duration_seconds
          : 0.0;

  active_take_id_ =
      std::string{master_take_id} + "__" + std::string{camera_id};
  active_take_label_ = "Angle " + std::string{camera_id};
  active_take_mp4_ = takes_dir / (active_take_id_ + ".mp4");
  active_take_bytes_ = 2048ULL;
  active_take_partial_sec_ = 0.0;
  preflight_conditions_.operation_in_progress = true;

  VideoRecorderConfig rcfg;
  rcfg.target_width = std::min<int>(static_cast<int>(last_backbuffer_w_), 1920);
  rcfg.target_height = std::min<int>(static_cast<int>(last_backbuffer_h_), 1080);
  rcfg.fps = (settings_.export_config.fps == 60) ? 60 : 30;
  rcfg.bitrate_bps = 16'000'000U;
  rcfg.enable_audio = false; // Audio mixes continuously from master take

  std::string rec_err;
  if (!video_recorder_.start(active_take_mp4_, rcfg, &rec_err)) {
    capture_clock_.stop();
    capture_clock_.acknowledge_finalized();
    preflight_conditions_.operation_in_progress = false;
    reshoot_angle_active_ = false;
    active_take_id_.clear();
    active_take_mp4_.clear();
    status_banner_ = "3D angle recorder failed: " + rec_err;
    return false;
  }

  live_camera_preview_ = true;
  status_banner_ = "Shooting 3D camera pass '" + reshoot_target_camera_id_ +
                   "' for " + reshoot_master_take_id_ + " (" +
                   format_hotkey(settings_.rec_stop_hotkey) + " to stop).";
  show_hud_toast(status_banner_, 3.5);
  return true;
}

bool DirectorUI::rename_take_label(int take_index, std::string_view new_label) {
  if (take_index < 0 || take_index >= static_cast<int>(takes_.size())) {
    return false;
  }
  std::string clean_label;
  clean_label.reserve(new_label.size());
  for (const char ch : new_label) {
    if (static_cast<unsigned char>(ch) >= 0x20U && ch != '\x7F') {
      clean_label.push_back(ch);
    }
  }

  TakeRecord &target = takes_[static_cast<std::size_t>(take_index)];
  target.label = clean_label;
  if (!persist_take_manifest(take_index)) {
    status_banner_ = "Renamed in memory, but could not write manifest for '" +
                     target.id + "'.";
    return false;
  }
  spdlog::info("Renamed take '{}' label to '{}'.", target.id, clean_label);
  status_banner_ = clean_label.empty()
                       ? ("Cleared label for '" + target.id + "'.")
                       : ("Renamed '" + target.id + "' to '" + clean_label +
                          "'.");
  return true;
}

void DirectorUI::open_takes_folder() {
  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  std::filesystem::create_directories(takes_dir, ec);
  ShellExecuteW(nullptr, L"open", takes_dir.c_str(), nullptr, nullptr,
                SW_SHOWNORMAL);
  status_banner_ = "Opened Takes folder: " + path_to_utf8(takes_dir);
}

void DirectorUI::delete_take_files(int take_index) {
  if (take_index < 0 || take_index >= static_cast<int>(takes_.size())) {
    return;
  }
  if (video_exporter_.progress().running) {
    status_banner_ = "Cannot delete take while an export is running.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  const TakeRecord target = takes_[static_cast<std::size_t>(take_index)];
  if (!active_take_id_.empty() && active_take_id_ == target.id) {
    status_banner_ = "Cannot delete take while recording is active.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }

  if (!target.mp4_path.empty()) {
    video_player_.invalidate_file(target.mp4_path);
    audio_playback_.invalidate_file(target.mp4_path);
  }
  for (const auto &[cam_id, ang_path] : target.angle_mp4s) {
    (void)cam_id;
    if (!ang_path.empty() && ang_path != target.mp4_path) {
      video_player_.invalidate_file(ang_path);
      audio_playback_.invalidate_file(ang_path);
    }
  }

  std::vector<std::string> remove_errors;
  auto try_remove_file = [&](const std::filesystem::path &path) {
    if (path.empty()) {
      return;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
      return;
    }
    if (!std::filesystem::remove(path, ec) || ec) {
      remove_errors.push_back(path.filename().string() +
                              (ec ? (" (" + ec.message() + ")") : ""));
    }
  };

  for (const auto &[cam_id, ang_path] : target.angle_mp4s) {
    (void)cam_id;
    if (!ang_path.empty() && ang_path != target.mp4_path) {
      try_remove_file(ang_path);
    }
  }
  try_remove_file(target.mp4_path);
  try_remove_file(target.manifest_path);
  if (!target.manifest_path.empty()) {
    auto replay = target.manifest_path;
    replay.replace_extension();
    replay.replace_extension(".screplay");
    try_remove_file(replay);
  }

  std::vector<std::string> doomed_clip_ids;
  for (const auto &clip : sequence_.clips()) {
    if (clip.take_id == target.id) {
      doomed_clip_ids.push_back(clip.id);
    }
  }
  if (!doomed_clip_ids.empty()) {
    for (const auto &cid : doomed_clip_ids) {
      sequence_.remove(cid);
    }
    undo_stack_.clear();
    redo_stack_.clear();
    selected_clip_ = sequence_.clips().empty()
                         ? -1
                         : std::min(selected_clip_,
                                    static_cast<int>(sequence_.clips().size()) - 1);
    sync_sequence_transport();
  }

  if (pending_delete_take_id_ == target.id) {
    pending_delete_take_id_.clear();
  }
  if (renaming_take_id_ == target.id) {
    renaming_take_id_.clear();
  }

  scan_takes_directory();
  refresh_storage_status();
  select_source_take(takes_.empty() ? -1 : static_cast<int>(takes_.size()) - 1);

  if (remove_errors.empty()) {
    std::string msg = "Deleted take '" + target.id + "' (" +
                      format_bytes_human(target.byte_size) + ")";
    if (!doomed_clip_ids.empty()) {
      msg += " and removed " + std::to_string(doomed_clip_ids.size()) +
             " timeline clip(s)";
    }
    msg += ".";
    status_banner_ = msg;
    show_hud_toast(msg, 3.0);
    spdlog::info("{}", msg);
  } else {
    status_banner_ = "Partial delete error for '" + target.id +
                     "': could not remove " + remove_errors.front();
    show_hud_toast(status_banner_, 4.5);
    spdlog::warn("{}", status_banner_);
  }
}

void DirectorUI::tick_recording(double delta_seconds) {
  const double clamped_dt = std::clamp(delta_seconds, 0.0, 0.25);
  if (hud_toast_timer_ > 0.0) {
    hud_toast_timer_ = std::max(0.0, hud_toast_timer_ - clamped_dt);
  }

  if (capture_clock_.state() == CaptureState::recording && !recording_paused_) {
    active_take_partial_sec_ += clamped_dt;
    const auto dt_us = std::chrono::duration_cast<Timestamp>(
        std::chrono::duration<double>(clamped_dt));
    if (dt_us > Timestamp::zero()) {
      capture_clock_.advance(dt_us);
    }
    const auto rstats = video_recorder_.stats();
    const std::uint64_t min_est =
        2048ULL + static_cast<std::uint64_t>(
                      std::max(0.0, static_cast<double>(
                                        capture_clock_.elapsed().count()) /
                                        1'000'000.0) *
                      static_cast<double>(kEstimatedActiveBytesPerSec));
    active_take_bytes_ = std::max(rstats.bytes_on_disk, min_est);

    if (capture_clock_.state() == CaptureState::pending_finalization ||
        (reshoot_angle_active_ && reshoot_replay_actors_ &&
         reshoot_target_duration_sec_ > 0.2 &&
         (static_cast<double>(capture_clock_.elapsed().count()) / 1'000'000.0) >=
             reshoot_target_duration_sec_)) {
      (void)stop_recording(false);
      return;
    }
  }

  storage_poll_accum_ += clamped_dt;
  if (storage_poll_accum_ >= 1.0) {
    storage_poll_accum_ = 0.0;
    refresh_storage_status();

    if (capture_clock_.state() == CaptureState::recording &&
        storage_status_.health == StorageHealth::full) {
      (void)stop_recording(true);
    }
  }
}

void DirectorUI::tick_scene_bridge(SkyrimSceneBridge &bridge) {
  const bool capturing =
      (capture_clock_.state() == CaptureState::recording) &&
      !recording_paused_ && !reshoot_angle_active_;

  const CameraRig *live_rig_ptr = nullptr;
  const bool want_live_cam =
      live_camera_preview_ ||
      (capture_clock_.state() == CaptureState::recording &&
       reshoot_angle_active_);
  if (want_live_cam) {
    live_rig_ptr = find_rig_by_id(active_monitor_camera_id());
  }

  const SceneFrame *replay_frame_ptr = nullptr;
  SceneFrame sampled_frame{};
  bool apply_replay_actors = false;
  Vector3 scene_origin{};

  if (reshoot_angle_active_ && reshoot_replay_actors_ &&
      loaded_replay_buffer_.frame_count() > 0) {
    const auto samp = loaded_replay_buffer_.sample(capture_clock_.elapsed());
    if (samp.frame.has_value()) {
      sampled_frame = *samp.frame;
      replay_frame_ptr = &sampled_frame;
      apply_replay_actors = true;
      scene_origin = loaded_replay_header_.scene_origin;
    }
  } else if (capturing && replay_session_.is_active()) {
    if (const auto lf = replay_session_.latest_frame(); lf.has_value() &&
        lf->actor_count > 0) {
      scene_origin = lf->actors[0].position;
    }
  }

  const double elapsed_sec =
      static_cast<double>(capture_clock_.elapsed().count()) / 1'000'000.0;
  bridge.schedule_game_thread_tick(
      capturing, capture_clock_.elapsed(),
      capturing ? &replay_session_ : nullptr, live_rig_ptr,
      !want_live_cam, replay_frame_ptr, apply_replay_actors, scene_origin,
      elapsed_sec);
  live_telemetry_ = bridge.latest_snapshot();
}

void DirectorUI::render_hud_strip() {
  const bool is_recording = (capture_clock_.state() == CaptureState::recording);
  const bool storage_alert =
      (storage_status_.health != StorageHealth::ok) || full_alert_latched_;
  const bool show_toast = (hud_toast_timer_ > 0.0 && !hud_toast_.empty());

  if (!is_recording && !storage_alert && !show_toast) {
    return;
  }

  ImGui::SetNextWindowPos(ImVec2(16.0F, 16.0F), ImGuiCond_Always);
  ImGui::SetNextWindowBgAlpha(0.84F);
  constexpr ImGuiWindowFlags kHudFlags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;

  if (!ImGui::Begin("##SkyrimCinemaHUD", nullptr, kHudFlags)) {
    ImGui::End();
    return;
  }

  if (is_recording) {
    if (recording_paused_) {
      ImGui::TextColored(ImVec4(0.98F, 0.78F, 0.25F, 1.0F), "[PAUSED]");
    } else {
      ImGui::TextColored(ImVec4(0.98F, 0.25F, 0.25F, 1.0F), "[REC]");
    }
    ImGui::SameLine();
    ImGui::Text("%s  %s  (%s)  |  %s: Pause  %s: Stop", active_take_id_.c_str(),
                format_timecode(capture_clock_.elapsed()).c_str(),
                recording_mode_ == RecordingMode::rolling ? "Rolling" : "Timed",
                format_hotkey(settings_.rec_pause_hotkey).c_str(),
                format_hotkey(settings_.rec_stop_hotkey).c_str());
  } else {
    ImGui::TextColored(ImVec4(0.75F, 0.85F, 0.96F, 1.0F), "[CINEMA]");
  }

  if (storage_status_.health == StorageHealth::full || full_alert_latched_) {
    ImGui::SameLine();
    ImGui::TextColored(
        ImVec4(1.0F, 0.28F, 0.28F, 1.0F), "[STORAGE FULL - %s free]",
        format_bytes_human(storage_status_.remaining_budget_bytes).c_str());
  } else if (storage_status_.health == StorageHealth::low) {
    ImGui::SameLine();
    ImGui::TextColored(
        ImVec4(0.98F, 0.76F, 0.25F, 1.0F), "[LOW STORAGE - %s free]",
        format_bytes_human(storage_status_.remaining_budget_bytes).c_str());
  }

  if (show_toast) {
    ImGui::TextColored(ImVec4(0.92F, 0.92F, 0.95F, 1.0F), "%s",
                       hud_toast_.c_str());
  }

  ImGui::End();
}

HotkeyBinding *DirectorUI::hotkey_for_target(RebindTarget target) noexcept {
  switch (target) {
  case RebindTarget::toggle:
    return &settings_.toggle_hotkey;
  case RebindTarget::rec_start:
    return &settings_.rec_start_hotkey;
  case RebindTarget::rec_stop:
    return &settings_.rec_stop_hotkey;
  case RebindTarget::rec_pause:
    return &settings_.rec_pause_hotkey;
  case RebindTarget::none:
  default:
    return nullptr;
  }
}

HotkeyBinding *DirectorUI::hotkey_for_slot(HotkeySlot slot) noexcept {
  switch (slot) {
  case HotkeySlot::toggle:
    return &settings_.toggle_hotkey;
  case HotkeySlot::rec_start:
    return &settings_.rec_start_hotkey;
  case HotkeySlot::rec_pause:
    return &settings_.rec_pause_hotkey;
  case HotkeySlot::rec_stop:
  default:
    return &settings_.rec_stop_hotkey;
  }
}

HotkeySlot DirectorUI::slot_for_target(RebindTarget target) noexcept {
  switch (target) {
  case RebindTarget::rec_start:
    return HotkeySlot::rec_start;
  case RebindTarget::rec_pause:
    return HotkeySlot::rec_pause;
  case RebindTarget::rec_stop:
    return HotkeySlot::rec_stop;
  case RebindTarget::toggle:
  case RebindTarget::none:
  default:
    return HotkeySlot::toggle;
  }
}

void DirectorUI::sync_text_buffers_from_settings() {
  std::memset(export_folder_buf_, 0, sizeof(export_folder_buf_));
  const auto exp_count =
      std::min<std::size_t>(settings_.export_config.output_folder.size(),
                            sizeof(export_folder_buf_) - 1);
  std::memcpy(export_folder_buf_, settings_.export_config.output_folder.data(),
              exp_count);

  std::memset(takes_folder_buf_, 0, sizeof(takes_folder_buf_));
  const auto take_count =
      std::min<std::size_t>(settings_.storage_config.takes_folder.size(),
                            sizeof(takes_folder_buf_) - 1);
  std::memcpy(takes_folder_buf_, settings_.storage_config.takes_folder.data(),
              take_count);

  const std::filesystem::path proj =
      resolved_export_dir() / "SkyrimCinemaProject.scproj.json";
  const std::string proj_utf8 = path_to_utf8(proj);
  std::memset(project_path_buf_, 0, sizeof(project_path_buf_));
  const auto p_count =
      std::min<std::size_t>(proj_utf8.size(), sizeof(project_path_buf_) - 1);
  std::memcpy(project_path_buf_, proj_utf8.data(), p_count);

  std::memset(title_overlay_buf_, 0, sizeof(title_overlay_buf_));
  const auto t_count =
      std::min<std::size_t>(settings_.export_config.title_text.size(),
                            sizeof(title_overlay_buf_) - 1);
  std::memcpy(title_overlay_buf_, settings_.export_config.title_text.data(),
              t_count);
}

void DirectorUI::scan_exports_directory() {
  exports_.clear();
  const auto exp_dir = resolved_export_dir();
  std::error_code ec;
  if (!std::filesystem::exists(exp_dir, ec) || ec) {
    return;
  }

  for (const auto &entry : std::filesystem::directory_iterator(exp_dir, ec)) {
    if (ec) {
      break;
    }
    if (entry.is_regular_file(ec) && !ec) {
      if (to_lower_copy(entry.path().extension().string()) != ".mp4") {
        continue;
      }
      const Mp4Metadata meta = probe_mp4_metadata(entry.path());
      ExportRecord rec;
      rec.name = entry.path().filename().string();
      rec.path = entry.path();
      rec.is_png_sequence = false;
      rec.duration_seconds = meta.duration_seconds;
      rec.byte_size =
          std::max<std::uint64_t>(meta.byte_size,
                                  static_cast<std::uint64_t>(entry.file_size(ec)));
      rec.width = meta.width;
      rec.height = meta.height;
      rec.has_audio = meta.has_audio;
      exports_.push_back(std::move(rec));
    } else if (entry.is_directory(ec) && !ec) {
      if (!std::filesystem::exists(entry.path() / "frame_000001.png", ec) ||
          ec) {
        continue;
      }
      std::uint64_t total_bytes = 0;
      std::uint64_t frame_count = 0;
      for (const auto &fentry :
           std::filesystem::directory_iterator(entry.path(), ec)) {
        if (!ec && fentry.is_regular_file(ec)) {
          ++frame_count;
          total_bytes += static_cast<std::uint64_t>(fentry.file_size(ec));
        }
      }
      ExportRecord rec;
      rec.name = entry.path().filename().string();
      rec.path = entry.path();
      rec.is_png_sequence = true;
      rec.duration_seconds = static_cast<double>(frame_count) /
                             static_cast<double>(std::max(1, settings_.export_config.fps));
      rec.byte_size = total_bytes;
      exports_.push_back(std::move(rec));
    }
  }

  std::sort(exports_.begin(), exports_.end(),
            [](const ExportRecord &a, const ExportRecord &b) {
              return a.name > b.name;
            });
}

void DirectorUI::open_exports_folder() {
  const auto exp_dir = resolved_export_dir();
  std::error_code ec;
  std::filesystem::create_directories(exp_dir, ec);
  ShellExecuteW(nullptr, L"open", exp_dir.c_str(), nullptr, nullptr,
                SW_SHOWNORMAL);
  status_banner_ = "Opened Exports folder: " + path_to_utf8(exp_dir);
}

void DirectorUI::delete_export_entry(int export_index) {
  if (export_index < 0 || export_index >= static_cast<int>(exports_.size())) {
    return;
  }
  const ExportRecord target = exports_[static_cast<std::size_t>(export_index)];
  if (video_exporter_.progress().running &&
      video_exporter_.progress().output_path == target.path) {
    status_banner_ = "Cannot delete export while it is actively rendering.";
    return;
  }

  if (!target.is_png_sequence) {
    video_player_.invalidate_file(target.path);
    audio_playback_.invalidate_file(target.path);
  }

  std::error_code ec;
  bool ok = false;
  if (target.is_png_sequence) {
    ok = (std::filesystem::remove_all(target.path, ec) > 0) && !ec;
  } else {
    ok = std::filesystem::remove(target.path, ec) && !ec;
  }
  if (pending_delete_export_name_ == target.name) {
    pending_delete_export_name_.clear();
  }
  scan_exports_directory();
  if (ok) {
    status_banner_ = "Deleted export '" + target.name + "' (" +
                     format_bytes_human(target.byte_size) + ").";
    show_hud_toast(status_banner_, 3.0);
  } else {
    status_banner_ = "Could not remove export '" + target.name +
                     (ec ? ("': " + ec.message()) : "'.");
  }
}

void DirectorUI::save_settings_safe(const char *success_message) {
  try {
    save_director_settings(settings_, ini_path_);
    refresh_conflict_cache();
    status_banner_ = success_message;
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Settings save failed: "} + error.what();
  }
}

bool DirectorUI::handle_hotkey_rebind(std::uint32_t vk, bool shift, bool ctrl,
                                      bool alt) {
  if (rebind_target_ == RebindTarget::none) {
    return false;
  }
  if (vk == VK_ESCAPE) {
    rebind_target_ = RebindTarget::none;
    status_banner_ = "Hotkey rebind cancelled.";
    return true;
  }
  if (!is_supported_hotkey_vk(vk)) {
    return true;
  }

  const HotkeySlot slot = slot_for_target(rebind_target_);
  const HotkeyBinding candidate{vk, shift, ctrl, alt, true};
  const ConflictReport report =
      analyze_hotkey_conflict(slot, candidate, settings_, game_key_bindings_);

  if (report.worst == ConflictSeverity::clean) {
    *hotkey_for_target(rebind_target_) = candidate;
    rebind_target_ = RebindTarget::none;
    conflict_prompt_.active = false;
    save_settings_safe("Saved conflict-free hotkey to SkyrimCinema.ini.");
    return true;
  }

  // Trigger interactive conflict resolution in Settings tab!
  conflict_prompt_.active = true;
  conflict_prompt_.slot = slot;
  conflict_prompt_.candidate = candidate;
  conflict_prompt_.report = report;
  conflict_prompt_.suggested =
      suggest_clean_hotkey(slot, settings_, game_key_bindings_);
  rebind_target_ = RebindTarget::none;
  status_banner_ = "Hotkey conflict detected for " + format_hotkey(candidate) +
                   " — choose a resolution in Settings.";
  return true;
}

void DirectorUI::push_undo_state() {
  constexpr std::size_t kMaxUndoDepth = 64;
  if (undo_stack_.size() >= kMaxUndoDepth) {
    undo_stack_.erase(undo_stack_.begin());
  }
  undo_stack_.push_back(sequence_.clips());
  redo_stack_.clear();
}

void DirectorUI::undo_edit() {
  if (undo_stack_.empty()) {
    return;
  }
  redo_stack_.push_back(sequence_.clips());
  EditSequence rebuilt;
  for (const auto &clip : undo_stack_.back()) {
    rebuilt.append(clip);
  }
  undo_stack_.pop_back();
  sequence_ = std::move(rebuilt);
  if (selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
    selected_clip_ = static_cast<int>(sequence_.clips().size()) - 1;
  }
  sync_sequence_transport();
  status_banner_ = "Undid timeline edit.";
}

void DirectorUI::redo_edit() {
  if (redo_stack_.empty()) {
    return;
  }
  undo_stack_.push_back(sequence_.clips());
  EditSequence rebuilt;
  for (const auto &clip : redo_stack_.back()) {
    rebuilt.append(clip);
  }
  redo_stack_.pop_back();
  sequence_ = std::move(rebuilt);
  if (selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
    selected_clip_ = static_cast<int>(sequence_.clips().size()) - 1;
  }
  sync_sequence_transport();
  status_banner_ = "Redid timeline edit.";
}

void DirectorUI::sync_sequence_transport() {
  sequence_transport_.set_duration(sequence_.duration());
}

void DirectorUI::select_source_take(int take_index) {
  if (take_index >= 0 && take_index < static_cast<int>(takes_.size())) {
    selected_source_take_ = take_index;
    const auto &take = takes_[static_cast<std::size_t>(take_index)];
    const auto us = std::max<std::int64_t>(
        1'000'000LL, static_cast<std::int64_t>(
                         std::llround(take.duration_seconds * 1'000'000.0)));
    const Timestamp dur{us};
    source_transport_.set_duration(dur);
    source_transport_.seek(Timestamp::zero());
    source_transport_.mark_in();
    source_transport_.seek(std::min(dur, Timestamp{std::chrono::seconds{10}}));
    source_transport_.mark_out();
    source_transport_.seek(Timestamp::zero());
  } else {
    selected_source_take_ = -1;
    const Timestamp dur{std::chrono::seconds{60}};
    source_transport_.set_duration(dur);
    source_transport_.seek(Timestamp::zero());
    source_transport_.mark_in();
    source_transport_.seek(std::chrono::seconds{10});
    source_transport_.mark_out();
    source_transport_.seek(Timestamp::zero());
  }
}

void DirectorUI::insert_take_at(int take_index, std::size_t insert_pos,
                                bool full_take) {
  if (profiles_.empty()) {
    return;
  }
  const auto &rigs =
      profiles_[static_cast<std::size_t>(selected_profile_)].rigs;
  const auto rig_idx =
      std::clamp<int>(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
  const std::string camera_id = rigs[static_cast<std::size_t>(rig_idx)].id;

  std::string take_id = "demo-take-01";
  std::string label = "Synthetic Scene";
  Timestamp take_dur{std::chrono::seconds{60}};
  if (take_index >= 0 && take_index < static_cast<int>(takes_.size())) {
    const auto &t = takes_[static_cast<std::size_t>(take_index)];
    take_id = t.id;
    label = t.label.empty() ? t.id : t.label;
    take_dur = Timestamp{std::max<std::int64_t>(
        1'000'000LL, static_cast<std::int64_t>(
                         std::llround(t.duration_seconds * 1'000'000.0)))};
  }

  const Timestamp out =
      full_take ? take_dur
                : std::min(take_dur, Timestamp{std::chrono::seconds{10}});
  try {
    push_undo_state();
    EditClip clip;
    clip.id = "cut-" + std::to_string(next_clip_number_++);
    clip.take_id = std::move(take_id);
    clip.label = std::move(label);
    clip.take_duration = take_dur;
    clip.source_in = Timestamp::zero();
    clip.source_out = out;
    clip.camera_id = camera_id;
    const std::size_t clamped_pos =
        std::min(insert_pos, sequence_.clips().size());
    sequence_.insert_at(clamped_pos, std::move(clip));
    selected_clip_ = static_cast<int>(clamped_pos);
    sync_sequence_transport();
    preview_sequence_mode_ = true;
    status_banner_ = "Inserted '" + sequence_.clips()[clamped_pos].take_id +
                     "' onto timeline V1.";
  } catch (const std::exception &error) {
    if (!undo_stack_.empty()) {
      undo_stack_.pop_back();
    }
    status_banner_ = std::string{"Cannot insert clip: "} + error.what();
  }
}

void DirectorUI::append_marked_cut() {
  const auto in = source_transport_.mark_in_time();
  const auto out = source_transport_.mark_out_time();
  if (out <= in) {
    status_banner_ = "Mark Out must be after Mark In before adding a cut.";
    return;
  }
  if (profiles_.empty()) {
    return;
  }
  const auto &rigs =
      profiles_[static_cast<std::size_t>(selected_profile_)].rigs;
  const auto rig_idx =
      std::clamp<int>(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
  const std::string camera_id = rigs[static_cast<std::size_t>(rig_idx)].id;

  std::string take_id = "demo-take-01";
  std::string label = "Synthetic Scene";
  if (selected_source_take_ >= 0 &&
      selected_source_take_ < static_cast<int>(takes_.size())) {
    const auto &t = takes_[static_cast<std::size_t>(selected_source_take_)];
    take_id = t.id;
    label = t.label.empty() ? t.id : t.label;
  }

  try {
    push_undo_state();
    EditClip clip;
    clip.id = "cut-" + std::to_string(next_clip_number_++);
    clip.take_id = std::move(take_id);
    clip.label = std::move(label);
    clip.take_duration = source_transport_.duration();
    clip.source_in = in;
    clip.source_out = out;
    clip.camera_id = camera_id;
    sequence_.append(std::move(clip));
    selected_clip_ = static_cast<int>(sequence_.clips().size()) - 1;
    sync_sequence_transport();
    status_banner_ = "Added cut (" + format_timecode(out - in) +
                     ") on camera '" + camera_id + "'.";
  } catch (const std::exception &error) {
    if (!undo_stack_.empty()) {
      undo_stack_.pop_back();
    }
    status_banner_ = std::string{"Cannot add cut: "} + error.what();
  }
}

std::string DirectorUI::active_monitor_camera_id() const {
  if (profiles_.empty()) {
    return "wide";
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  const auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rigs.empty()) {
    return "wide";
  }
  const int r_idx =
      std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
  return rigs[static_cast<std::size_t>(r_idx)].id;
}

const CameraRig *DirectorUI::find_rig_by_id(std::string_view camera_id) const {
  if (profiles_.empty() || camera_id.empty()) {
    return nullptr;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  for (const auto &rig : profiles_[static_cast<std::size_t>(p_idx)].rigs) {
    if (rig.id == camera_id) {
      return &rig;
    }
  }
  for (const auto &prof : profiles_) {
    for (const auto &rig : prof.rigs) {
      if (rig.id == camera_id) {
        return &rig;
      }
    }
  }
  return nullptr;
}

ExportCameraSource
DirectorUI::resolve_camera_source(std::string_view take_id,
                                  std::string_view camera_id,
                                  bool *out_is_real_angle) const {
  ExportCameraSource result;
  if (out_is_real_angle) {
    *out_is_real_angle = false;
  }
  const TakeRecord *take_rec = nullptr;
  for (const auto &t : takes_) {
    if (t.id == take_id) {
      take_rec = &t;
      break;
    }
  }
  if (take_rec == nullptr) {
    return result;
  }

  result.mp4_path = take_rec->mp4_path;
  const std::string cam{camera_id.empty() ? take_rec->primary_camera_id
                                          : camera_id};

  if (!cam.empty()) {
    const auto it = take_rec->angle_mp4s.find(cam);
    if (it != take_rec->angle_mp4s.end() && !it->second.empty()) {
      std::error_code ec;
      if (std::filesystem::exists(it->second, ec) && !ec) {
        result.mp4_path = it->second;
        if (out_is_real_angle) {
          *out_is_real_angle = true;
        }
        return result;
      }
    }
  }

  if (cam == take_rec->primary_camera_id && !take_rec->mp4_path.empty()) {
    if (out_is_real_angle) {
      *out_is_real_angle = true;
    }
    return result;
  }

  // Fallback to deterministic virtual camera crop framing from setup rig specs.
  const CameraRig *active_rig = find_rig_by_id(cam);
  const CameraRig *primary_rig =
      find_rig_by_id(take_rec->primary_camera_id.empty()
                         ? std::string_view{"wide"}
                         : std::string_view{take_rec->primary_camera_id});
  if (active_rig != nullptr && primary_rig != nullptr &&
      active_rig->id != primary_rig->id) {
    const NormalizedCropRect crop =
        compute_virtual_camera_crop(*active_rig, *primary_rig);
    result.u0 = crop.u0;
    result.v0 = crop.v0;
    result.u1 = crop.u1;
    result.v1 = crop.v1;
  }
  return result;
}

void DirectorUI::select_monitor_camera(int rig_index) {
  if (profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  const auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rig_index < 0 || rig_index >= static_cast<int>(rigs.size())) {
    return;
  }
  selected_rig_ = rig_index;
  const std::string &cam_id = rigs[static_cast<std::size_t>(rig_index)].id;

  if (!preview_sequence_mode_) {
    status_banner_ = "Source Monitor switched to camera '" + cam_id + "'.";
    return;
  }

  // Program mode: live-cut split at playhead OR update selected clip camera
  const Timestamp ph = sequence_transport_.playhead();
  const auto samp = sequence_.sample(ph);
  if (live_cut_on_cam_switch_ && samp.has_value() &&
      samp->camera_id != cam_id) {
    constexpr Timestamp::rep kMinSplitMarginUs = 120'000LL;
    if (samp->clip_local_time.count() > kMinSplitMarginUs &&
        (samp->clip_duration - samp->clip_local_time).count() >
            kMinSplitMarginUs) {
      try {
        push_undo_state();
        const std::string right_id =
            "cut-" + std::to_string(next_clip_number_++);
        sequence_.split(samp->clip_id, ph, right_id);
        const std::size_t right_idx = samp->clip_index + 1U;
        if (right_idx < sequence_.clips().size()) {
          const EditClip &rc = sequence_.clips()[right_idx];
          sequence_.update_clip_properties(
              rc.id, rc.speed, rc.opacity, rc.volume, rc.muted,
              rc.transition_in, rc.transition_out, cam_id);
          selected_clip_ = static_cast<int>(right_idx);
        }
        sync_sequence_transport();
        status_banner_ = "Live Cut at " + format_timecode(ph) +
                         " -> Camera '" + cam_id + "'.";
        return;
      } catch (const std::exception &) {
        if (!undo_stack_.empty()) {
          undo_stack_.pop_back();
        }
      }
    }
  }

  if (selected_clip_ >= 0 &&
      selected_clip_ < static_cast<int>(sequence_.clips().size())) {
    const EditClip clip =
        sequence_.clips()[static_cast<std::size_t>(selected_clip_)];
    if (clip.camera_id != cam_id) {
      push_undo_state();
      sequence_.update_clip_properties(
          clip.id, clip.speed, clip.opacity, clip.volume, clip.muted,
          clip.transition_in, clip.transition_out, cam_id);
      sync_sequence_transport();
      status_banner_ = "Assigned camera '" + cam_id + "' to '" + clip.id + "'.";
    }
  }
}

void DirectorUI::append_cut_and_continue() {
  const Timestamp in = source_transport_.mark_in_time();
  const Timestamp ph = source_transport_.playhead();
  const Timestamp mark_out = source_transport_.mark_out_time();
  const Timestamp dur = source_transport_.duration();
  constexpr Timestamp::rep kMinCutUs = 100'000LL;

  Timestamp out = mark_out;
  if (ph.count() > in.count() + kMinCutUs) {
    out = ph;
  }
  out = std::clamp(out, Timestamp::zero(), dur);
  if (out.count() <= in.count() + kMinCutUs) {
    // Fallback: advance 3s forward from playhead/in if at exact in point
    out = std::min(dur, Timestamp{in.count() + 3'000'000LL});
  }
  if (out <= in) {
    status_banner_ = "Move playhead forward from Mark In before cutting.";
    return;
  }

  const std::string camera_id = active_monitor_camera_id();
  std::string take_id = "demo-take-01";
  std::string label = "Synthetic Scene";
  if (selected_source_take_ >= 0 &&
      selected_source_take_ < static_cast<int>(takes_.size())) {
    const auto &t = takes_[static_cast<std::size_t>(selected_source_take_)];
    take_id = t.id;
    label = t.label.empty() ? t.id : t.label;
  }

  try {
    push_undo_state();
    EditClip clip;
    clip.id = "cut-" + std::to_string(next_clip_number_++);
    clip.take_id = std::move(take_id);
    clip.label = std::move(label);
    clip.take_duration = dur;
    clip.source_in = in;
    clip.source_out = out;
    clip.camera_id = camera_id;
    sequence_.append(std::move(clip));
    selected_clip_ = static_cast<int>(sequence_.clips().size()) - 1;
    sync_sequence_transport();

    // Advance Source In to `out` so filmmaker can immediately switch cameras & continue cutting!
    source_transport_.seek(out);
    source_transport_.mark_in();
    source_transport_.seek(dur);
    source_transport_.mark_out();
    source_transport_.seek(out);

    status_banner_ = "Cut [" + format_timecode(in) + " -> " +
                     format_timecode(out) + "] on '" + camera_id +
                     "' | Next In @ " + format_timecode(out) +
                     " (pick next camera to continue)";
  } catch (const std::exception &error) {
    if (!undo_stack_.empty()) {
      undo_stack_.pop_back();
    }
    status_banner_ = std::string{"Cannot add cut: "} + error.what();
  }
}

void DirectorUI::split_selected_at_playhead() {
  if (sequence_.clips().empty()) {
    status_banner_ = "Timeline has no clips to split.";
    return;
  }
  const Timestamp ph = sequence_transport_.playhead();
  const auto samp = sequence_.sample(ph);
  if (!samp.has_value()) {
    status_banner_ =
        "Move timeline playhead strictly inside a clip to split (C).";
    return;
  }
  try {
    push_undo_state();
    const std::string right_id = "cut-" + std::to_string(next_clip_number_++);
    sequence_.split(samp->clip_id, ph, right_id);
    selected_clip_ = static_cast<int>(samp->clip_index + 1);
    sync_sequence_transport();
    status_banner_ =
        "Split '" + samp->clip_id + "' at " + format_timecode(ph) + ".";
  } catch (const std::exception &error) {
    if (!undo_stack_.empty()) {
      undo_stack_.pop_back();
    }
    status_banner_ = std::string{"Cannot split clip: "} + error.what();
  }
}

void DirectorUI::duplicate_selected_clip() {
  if (selected_clip_ < 0 ||
      selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
    status_banner_ = "Select a clip on the timeline to duplicate.";
    return;
  }
  const std::string src_id =
      sequence_.clips()[static_cast<std::size_t>(selected_clip_)].id;
  try {
    push_undo_state();
    sequence_.duplicate(src_id, "cut-" + std::to_string(next_clip_number_++));
    ++selected_clip_;
    sync_sequence_transport();
    status_banner_ = "Duplicated clip '" + src_id + "'.";
  } catch (const std::exception &error) {
    if (!undo_stack_.empty()) {
      undo_stack_.pop_back();
    }
    status_banner_ = std::string{"Cannot duplicate clip: "} + error.what();
  }
}

void DirectorUI::delete_selected_clip() {
  if (selected_clip_ < 0 ||
      selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
    return;
  }
  const std::string id =
      sequence_.clips()[static_cast<std::size_t>(selected_clip_)].id;
  push_undo_state();
  sequence_.remove(id);
  if (selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
    selected_clip_ = static_cast<int>(sequence_.clips().size()) - 1;
  }
  sync_sequence_transport();
  status_banner_ = "Removed '" + id + "' from timeline.";
}

void DirectorUI::save_project_file() {
  try {
    const auto path = utf8_to_path(project_path_buf_);
    save_sequence_project(sequence_, path);
    status_banner_ = "Saved sequence project (" +
                     std::to_string(sequence_.clips().size()) + " clips).";
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Project save failed: "} + error.what();
  }
}

void DirectorUI::load_project_file() {
  try {
    const auto path = utf8_to_path(project_path_buf_);
    EditSequence loaded = load_sequence_project(path);
    push_undo_state();
    sequence_ = std::move(loaded);
    selected_clip_ = sequence_.clips().empty() ? -1 : 0;
    preview_sequence_mode_ = !sequence_.clips().empty();
    sync_sequence_transport();
    status_banner_ = "Loaded sequence project (" +
                     std::to_string(sequence_.clips().size()) + " clips).";
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Project load failed: "} + error.what();
  }
}

void DirectorUI::handle_nle_keydown(std::uint32_t vk, bool ctrl, bool k_held,
                                    bool want_text_input) {
  if (want_text_input) {
    return;
  }
  auto &active =
      preview_sequence_mode_ ? sequence_transport_ : source_transport_;
  if (ctrl) {
    if (vk == 'Z') {
      undo_edit();
      return;
    }
    if (vk == 'Y') {
      redo_edit();
      return;
    }
    if (vk == 'D') {
      duplicate_selected_clip();
      return;
    }
    if (vk == 'S') {
      settings_.export_config.output_folder = export_folder_buf_;
      settings_.export_config.title_text = title_overlay_buf_;
      settings_.storage_config.takes_folder = takes_folder_buf_;
      save_settings_safe("Saved settings to SkyrimCinema.ini.");
      return;
    }
    if (vk == VK_OEM_PLUS || vk == VK_ADD) {
      timeline_zoom_px_per_sec_ =
          std::clamp(timeline_zoom_px_per_sec_ + 15.0F, 20.0F, 240.0F);
      return;
    }
    if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
      timeline_zoom_px_per_sec_ =
          std::clamp(timeline_zoom_px_per_sec_ - 15.0F, 20.0F, 240.0F);
      return;
    }
  }

  switch (vk) {
  case 'J':
    active.press_j(k_held);
    break;
  case 'K':
    active.press_k();
    break;
  case 'L':
    active.press_l(k_held);
    break;
  case VK_SPACE:
    active.toggle_play_pause();
    break;
  case VK_LEFT:
    active.step_frames(-1, static_cast<double>(settings_.export_config.fps));
    break;
  case VK_RIGHT:
    active.step_frames(1, static_cast<double>(settings_.export_config.fps));
    break;
  case VK_HOME:
    active.press_k();
    active.seek(Timestamp::zero());
    break;
  case VK_END:
    active.press_k();
    active.seek(active.duration());
    break;
  case VK_OEM_4: // '[' Zoom out
    timeline_zoom_px_per_sec_ =
        std::clamp(timeline_zoom_px_per_sec_ - 10.0F, 20.0F, 240.0F);
    break;
  case VK_OEM_6: // ']' Zoom in
    timeline_zoom_px_per_sec_ =
        std::clamp(timeline_zoom_px_per_sec_ + 10.0F, 20.0F, 240.0F);
    break;
  case 'I':
    source_transport_.mark_in();
    status_banner_ = "Marked In at " +
                     format_timecode(source_transport_.mark_in_time()) + ".";
    break;
  case 'O':
    source_transport_.mark_out();
    status_banner_ = "Marked Out at " +
                     format_timecode(source_transport_.mark_out_time()) + ".";
    break;
  case 'A':
    append_cut_and_continue();
    break;
  case 'C':
    preview_sequence_mode_ = true;
    split_selected_at_playhead();
    break;
  case '1':
  case '2':
  case '3':
  case '4': {
    select_monitor_camera(static_cast<int>(vk - '1'));
    break;
  }
  case VK_DELETE:
    delete_selected_clip();
    break;
  default:
    break;
  }
}

void DirectorUI::render(bool &panel_open, double delta_seconds) {
  panel_open_ref_ = panel_open;
  if (!panel_open) {
    return;
  }

  source_transport_.advance(delta_seconds);
  sequence_transport_.advance(delta_seconds);

  {
    const auto &active_tr =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    const bool steady_1x_forward =
        panel_open &&
        (active_tr.direction() == ShuttleDirection::forward) &&
        (std::abs(active_tr.rate() - 1.0) < 0.05);
    if (steady_1x_forward) {
      std::vector<AudioPlaybackTake> ap_takes;
      ap_takes.reserve(takes_.size());
      for (const auto &t : takes_) {
        if (!t.mp4_path.empty()) {
          ap_takes.push_back(AudioPlaybackTake{t.id, t.mp4_path});
        }
      }
      audio_playback_.set_takes(std::move(ap_takes));
      audio_playback_.set_sequence(sequence_);
      std::string src_id;
      if (!preview_sequence_mode_ && selected_source_take_ >= 0 &&
          selected_source_take_ < static_cast<int>(takes_.size())) {
        src_id = takes_[static_cast<std::size_t>(selected_source_take_)].id;
      }
      audio_playback_.update_playback_state(
          true, preview_sequence_mode_, std::move(src_id),
          active_tr.playhead(), monitor_volume_, monitor_muted_);
    } else {
      audio_playback_.stop();
    }
  }

  const ImGuiIO &io = ImGui::GetIO();
  const float width = std::min(1260.0F, io.DisplaySize.x * 0.92F);
  const float height = std::min(780.0F, io.DisplaySize.y * 0.90F);
  ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImVec2((io.DisplaySize.x - width) * 0.5F,
                                 (io.DisplaySize.y - height) * 0.5F),
                          ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(settings_.panel_opacity);

  if (!ImGui::Begin("Skyrim Cinema - Director NLE", &panel_open,
                    ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    panel_open_ref_ = panel_open;
    return;
  }
  panel_open_ref_ = panel_open;

  ImGui::Text(
      "Panel: %s  |  Rec Start: %s  |  Pause: %s  |  Stop: %s  |  Esc: Close",
      format_hotkey(settings_.toggle_hotkey).c_str(),
      format_hotkey(settings_.rec_start_hotkey).c_str(),
      format_hotkey(settings_.rec_pause_hotkey).c_str(),
      format_hotkey(settings_.rec_stop_hotkey).c_str());

  if (!status_banner_.empty()) {
    const bool is_alert =
        status_banner_.find("STORAGE FULL") != std::string::npos ||
        status_banner_.find("BLOCKED") != std::string::npos ||
        status_banner_.find("conflict") != std::string::npos ||
        status_banner_.find("failed") != std::string::npos;
    const ImVec4 banner_color = is_alert ? ImVec4(1.0F, 0.35F, 0.35F, 1.0F)
                                         : ImVec4(0.95F, 0.82F, 0.42F, 1.0F);
    ImGui::TextColored(banner_color, "%s", status_banner_.c_str());
  }
  ImGui::Separator();

  if (ImGui::BeginTabBar("DirectorTabs")) {
    if (ImGui::BeginTabItem("Record")) {
      render_record_tab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Edit (NLE)")) {
      render_edit_tab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Export")) {
      render_export_tab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Settings")) {
      render_settings_tab();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }

  ImGui::End();
}

void DirectorUI::render_popout_monitor() {
  if (!popout_monitor_) {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2(680.0F, 480.0F), ImGuiCond_FirstUseEver);
  if (ImGui::Begin("Skyrim Cinema - Video Monitor", &popout_monitor_,
                   ImGuiWindowFlags_NoCollapse)) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    render_video_monitor_pane(std::max(240.0F, avail.y), false);
  }
  ImGui::End();
}

void DirectorUI::render_storage_gauge() {
  const auto &st = storage_status_;
  const ImVec4 badge_color = (st.health == StorageHealth::full)
                                 ? ImVec4(0.95F, 0.25F, 0.25F, 1.0F)
                                 : ((st.health == StorageHealth::low)
                                        ? ImVec4(0.98F, 0.76F, 0.25F, 1.0F)
                                        : ImVec4(0.35F, 0.88F, 0.45F, 1.0F));

  ImGui::TextColored(badge_color, "Storage [%s]",
                     storage_health_label(st.health));
  ImGui::SameLine();
  ImGui::Text("%zu take(s) (%s / %s) | Avail: %s", st.take_count,
              format_bytes_human(st.used_by_takes_bytes).c_str(),
              format_bytes_human(st.cap_bytes).c_str(),
              format_bytes_human(st.remaining_budget_bytes).c_str());

  const float frac =
      (st.cap_bytes > 0)
          ? std::clamp(
                static_cast<float>(static_cast<double>(st.used_by_takes_bytes) /
                                   static_cast<double>(st.cap_bytes)),
                0.0F, 1.0F)
          : 1.0F;
  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, badge_color);
  ImGui::ProgressBar(frac, ImVec2(-1.0F, 14.0F));
  ImGui::PopStyleColor();

  const double est_mins =
      static_cast<double>(st.remaining_budget_bytes) /
      (static_cast<double>(kEstimatedActiveBytesPerSec) * 60.0);
  ImGui::Text("Disk Free: %s | Est. telemetry budget remaining: %.0f min",
              st.disk_query_ok ? format_bytes_human(st.free_disk_bytes).c_str()
                               : "N/A",
              est_mins);

  if (st.health == StorageHealth::full) {
    ImGui::TextColored(ImVec4(1.0F, 0.30F, 0.30F, 1.0F), "[STORAGE FULL] %s",
                       st.reason.c_str());
  } else if (st.health == StorageHealth::low) {
    ImGui::TextColored(ImVec4(0.98F, 0.76F, 0.25F, 1.0F), "[LOW STORAGE] %s",
                       st.reason.c_str());
  }
}

void DirectorUI::render_record_tab() {
  if (profiles_.empty()) {
    ImGui::TextUnformatted("No camera profiles loaded.");
    return;
  }
  selected_profile_ =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  auto &current = profiles_[static_cast<std::size_t>(selected_profile_)];

  const bool is_recording = (capture_clock_.state() == CaptureState::recording);
  preflight_conditions_.operation_in_progress = is_recording;
  preflight_conditions_.storage_budget_available =
      (storage_status_.health != StorageHealth::full);
  const auto report = run_preflight(current, preflight_conditions_);

  // Top Capture Deck Bar
  if (is_recording) {
    const auto rstats = video_recorder_.stats();
    ImGui::TextColored(recording_paused_ ? ImVec4(0.98F, 0.78F, 0.25F, 1.0F)
                                         : ImVec4(0.98F, 0.28F, 0.28F, 1.0F),
                       "%s  %s  %s  |  %s (%llu frames, %llu dropped)  [%s]",
                       recording_paused_ ? "[PAUSED]" : "[REC]",
                       active_take_id_.c_str(),
                       format_timecode(capture_clock_.elapsed()).c_str(),
                       format_bytes_human(active_take_bytes_).c_str(),
                       static_cast<unsigned long long>(rstats.frames_encoded),
                       static_cast<unsigned long long>(rstats.frames_dropped),
                       audio_capture_.is_active() ? "AUDIO" : "SILENT");
    ImGui::SameLine();
    if (ImGui::Button(recording_paused_ ? "Resume Rec" : "Pause Rec")) {
      (void)toggle_recording_pause();
    }
    ImGui::SameLine();
    if (ImGui::Button("Stop & Save Take")) {
      (void)stop_recording(false);
    }
  } else {
    const bool can_start =
        report.ready() && (storage_status_.health != StorageHealth::full);
    ImGui::BeginDisabled(!can_start);
    const std::string start_btn =
        "Start Take (" + format_hotkey(settings_.rec_start_hotkey) + ")";
    if (ImGui::Button(start_btn.c_str())) {
      (void)start_recording(take_label_buf_);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0F);
    ImGui::InputTextWithHint("##TakeLabel", "Optional scene/take label...",
                             take_label_buf_, sizeof(take_label_buf_));
    ImGui::SameLine();
    const char *cap_presets[]{"Native", "1080p", "720p"};
    ImGui::SetNextItemWidth(95.0F);
    ImGui::Combo("Capture", &capture_res_preset_, cap_presets, 3);
    ImGui::SameLine();
    ImGui::Checkbox("Game Audio (WASAPI)",
                    &settings_.export_config.include_game_audio);
    ImGui::SameLine();
    ImGui::Text("H.264%s @ %dfps",
                settings_.export_config.include_game_audio ? "+AAC" : "",
                (settings_.export_config.fps == 60 ? 60 : 30));
  }
  ImGui::Separator();

  // Two-Column Body: Camera Studio (Left) | Storage & Recorded Takes (Right)
  if (ImGui::BeginTable("RecordSplit", 2,
                        ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_BordersInnerV)) {
    ImGui::TableSetupColumn("Camera", ImGuiTableColumnFlags_WidthStretch,
                            0.48F);
    ImGui::TableSetupColumn("Takes", ImGuiTableColumnFlags_WidthStretch, 0.52F);
    ImGui::TableNextRow();

    ImGui::TableSetColumnIndex(0);
    if (ImGui::BeginCombo("Camera Profile", current.name.c_str())) {
      for (int idx = 0; idx < static_cast<int>(profiles_.size()); ++idx) {
        const bool is_selected = (idx == selected_profile_);
        if (ImGui::Selectable(
                profiles_[static_cast<std::size_t>(idx)].name.c_str(),
                is_selected)) {
          selected_profile_ = idx;
          selected_rig_ = 0;
        }
        if (is_selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }

    int mode = recording_mode_ == RecordingMode::timed ? 0 : 1;
    ImGui::RadioButton("Timed (20 min)", &mode, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Rolling (Last 20 min)", &mode, 1);
    recording_mode_ =
        (mode == 0) ? RecordingMode::timed : RecordingMode::rolling;
    ImGui::Checkbox("Acknowledge capture scope",
                    &preflight_conditions_.limitations_acknowledged);
    ImGui::SameLine();
    ImGui::Checkbox("Live 3D Cam Preview", &live_camera_preview_);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Position Skyrim's FreeCamera on the selected Camera Rig to frame shots in 3D");
    }

    ImGui::Text("Camera Rigs (%zu):", current.rigs.size());
    if (ImGui::BeginTable("RigsTable", 5,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
      ImGui::TableSetupColumn("ID");
      ImGui::TableSetupColumn("Role");
      ImGui::TableSetupColumn("Anchor");
      ImGui::TableSetupColumn("FOV");
      ImGui::TableSetupColumn("Motion");
      ImGui::TableHeadersRow();
      for (int r_idx = 0; r_idx < static_cast<int>(current.rigs.size());
           ++r_idx) {
        const auto &rig = current.rigs[static_cast<std::size_t>(r_idx)];
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (ImGui::Selectable(rig.id.c_str(), r_idx == selected_rig_,
                              ImGuiSelectableFlags_SpanAllColumns)) {
          selected_rig_ = r_idx;
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(rig.role.c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(rig.anchor.c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%.0f", static_cast<double>(rig.fov_degrees));
        ImGui::TableSetColumnIndex(4);
        ImGui::TextUnformatted(rig.motion.c_str());
      }
      ImGui::EndTable();
    }

    if (!current.rigs.empty()) {
      selected_rig_ = std::clamp(selected_rig_, 0,
                                 static_cast<int>(current.rigs.size()) - 1);
      auto &active_rig = current.rigs[static_cast<std::size_t>(selected_rig_)];
      float fov = active_rig.fov_degrees;
      if (ImGui::SliderFloat("Selected Rig FOV (deg)", &fov, 20.0F, 120.0F,
                             "%.0f deg")) {
        active_rig.fov_degrees = fov;
      }
    }

    ImGui::Separator();
    ImGui::Text("Preflight: %s  |  %s", report.ready() ? "READY" : "BLOCKED",
                report.recording_scope.c_str());
    if (live_telemetry_.valid) {
      ImGui::TextColored(
          ImVec4(0.45F, 0.90F, 0.60F, 1.0F),
          "Live Telemetry: %zu actor(s) tracked (Cell 0x%llX) | .screplay v2 Ready",
          live_telemetry_.actor_count,
          static_cast<unsigned long long>(live_telemetry_.location_id));
    } else {
      ImGui::TextDisabled(
          "Live Telemetry: Waiting for active Skyrim scene (.screplay v2)");
    }
    for (const auto &err : report.errors) {
      ImGui::TextColored(ImVec4(0.95F, 0.35F, 0.35F, 1.0F), "[BLOCKED] %s",
                         err.c_str());
    }

    ImGui::TableSetColumnIndex(1);
    render_storage_gauge();
    ImGui::Separator();
    ImGui::Text("Recorded Takes (%zu):", takes_.size());
    if (ImGui::BeginTable("TakesTable", 5,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_ScrollY,
                          ImVec2(0.0F, 260.0F))) {
      ImGui::TableSetupColumn("ID");
      ImGui::TableSetupColumn("Duration");
      ImGui::TableSetupColumn("Size");
      ImGui::TableSetupColumn("Status");
      ImGui::TableSetupColumn("Actions");
      ImGui::TableHeadersRow();
      for (int t_idx = static_cast<int>(takes_.size()) - 1; t_idx >= 0;
           --t_idx) {
        const auto &take = takes_[static_cast<std::size_t>(t_idx)];
        ImGui::PushID(t_idx);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::Text("%s%s", take.id.c_str(),
                    take.label.empty() ? ""
                                       : (" (" + take.label + ")").c_str());
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(
            format_timecode(Timestamp{static_cast<std::int64_t>(std::llround(
                                take.duration_seconds * 1'000'000.0))})
                .c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(format_bytes_human(take.byte_size).c_str());
        ImGui::TableSetColumnIndex(3);
        const bool is_partial =
            take.status.find("PARTIAL") != std::string::npos;
        ImGui::TextColored(is_partial ? ImVec4(1.0F, 0.35F, 0.35F, 1.0F)
                                      : ImVec4(0.45F, 0.88F, 0.50F, 1.0F),
                           "%s", is_partial ? "PARTIAL" : "OK");
        ImGui::TableSetColumnIndex(4);
        if (ImGui::SmallButton("Src")) {
          select_source_take(t_idx);
          preview_sequence_mode_ = false;
          status_banner_ = "Loaded '" + take.id + "' in Source Monitor.";
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+TL")) {
          insert_take_at(t_idx, sequence_.clips().size(), true);
        }
        ImGui::SameLine();
        if (pending_delete_take_id_ == take.id) {
          ImGui::PushStyleColor(ImGuiCol_Button,
                                ImVec4(0.75F, 0.16F, 0.16F, 1.0F));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                                ImVec4(0.90F, 0.24F, 0.24F, 1.0F));
          if (ImGui::SmallButton("Sure?")) {
            ImGui::PopStyleColor(2);
            delete_take_files(t_idx);
            ImGui::PopID();
            break;
          }
          ImGui::PopStyleColor(2);
          ImGui::SameLine();
          if (ImGui::SmallButton("No")) {
            pending_delete_take_id_.clear();
          }
        } else {
          if (ImGui::SmallButton("Del")) {
            pending_delete_take_id_ = take.id;
            renaming_take_id_.clear();
          }
        }
        ImGui::PopID();
      }
      ImGui::EndTable();
    }

    ImGui::EndTable();
  }
}

// -------------------------------------------------------------------------
// Tab 2: True 3-Pane Graphical Video NLE
// -------------------------------------------------------------------------

void DirectorUI::render_media_bin(float pane_height) {
  if (!ImGui::BeginChild("NleMediaBin", ImVec2(0.0F, pane_height), true)) {
    ImGui::EndChild();
    return;
  }
  ImGui::TextUnformatted("MEDIA BIN (Drag onto Timeline)");
  ImGui::SetNextItemWidth(-122.0F);
  ImGui::InputTextWithHint("##MediaFilter", "Filter takes...",
                           media_filter_buf_, sizeof(media_filter_buf_));
  ImGui::SameLine();
  if (ImGui::Button("Refresh")) {
    scan_takes_directory();
    refresh_storage_status();
  }
  ImGui::SameLine();
  if (ImGui::Button("Folder")) {
    open_takes_folder();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Open Takes folder in Windows Explorer");
  }
  ImGui::Separator();

  auto find_take_idx = [&](std::string_view id) -> int {
    for (int i = 0; i < static_cast<int>(takes_.size()); ++i) {
      if (takes_[static_cast<std::size_t>(i)].id == id) {
        return i;
      }
    }
    return -1;
  };

  if (!pending_delete_take_id_.empty()) {
    const int del_idx = find_take_idx(pending_delete_take_id_);
    if (del_idx < 0) {
      pending_delete_take_id_.clear();
    } else {
      const TakeRecord &victim = takes_[static_cast<std::size_t>(del_idx)];
      const std::size_t ref_clips = count_sequence_clips_for_take(victim.id);
      ImGui::PushStyleColor(ImGuiCol_ChildBg,
                            ImVec4(0.28F, 0.10F, 0.10F, 0.90F));
      if (ImGui::BeginChild("ConfirmDeleteTakeBox", ImVec2(0.0F, ref_clips > 0 ? 74.0F : 56.0F), true)) {
        ImGui::TextColored(ImVec4(1.0F, 0.72F, 0.72F, 1.0F),
                           "Delete '%s' (%s) from disk?", victim.id.c_str(),
                           format_bytes_human(victim.byte_size).c_str());
        if (ref_clips > 0) {
          ImGui::TextColored(
              ImVec4(1.0F, 0.85F, 0.45F, 1.0F),
              "Also removes %zu clip(s) using this take from Timeline V1.",
              ref_clips);
        }
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.75F, 0.16F, 0.16F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(0.92F, 0.24F, 0.24F, 1.0F));
        if (ImGui::SmallButton("Confirm Delete")) {
          ImGui::PopStyleColor(2);
          delete_take_files(del_idx);
        } else {
          ImGui::PopStyleColor(2);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel")) {
          pending_delete_take_id_.clear();
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleColor();
    }
  }

  if (!renaming_take_id_.empty()) {
    const int ren_idx = find_take_idx(renaming_take_id_);
    if (ren_idx < 0) {
      renaming_take_id_.clear();
    } else {
      ImGui::Text("Label for %s:", renaming_take_id_.c_str());
      ImGui::SetNextItemWidth(-108.0F);
      const bool enter_pressed = ImGui::InputTextWithHint(
          "##RenameTakeInput", "Scene / take label...", rename_label_buf_,
          sizeof(rename_label_buf_), ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine();
      if (ImGui::SmallButton("Save") || enter_pressed) {
        (void)rename_take_label(ren_idx, rename_label_buf_);
        renaming_take_id_.clear();
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("Cancel##Ren")) {
        renaming_take_id_.clear();
      }
      ImGui::Separator();
    }
  }

  const std::string filter_lower = to_lower_copy(media_filter_buf_);
  auto draw_media_row = [&](int idx, const std::string &id,
                            const std::string &label, double dur_sec,
                            std::uint64_t byte_size, const char *badge) {
    const std::string display = id + (label.empty() ? "" : " - " + label);
    if (!filter_lower.empty() &&
        to_lower_copy(display).find(filter_lower) == std::string::npos) {
      return;
    }
    ImGui::PushID(idx + 100);
    const ImVec4 col = clip_accent_color(id);
    ImGui::ColorButton("##Swatch", col,
                       ImGuiColorEditFlags_NoTooltip |
                           ImGuiColorEditFlags_NoPicker,
                       ImVec2(10.0F, 18.0F));
    ImGui::SameLine();

    const bool selected = (idx == selected_source_take_);
    const float reserve_w = (idx >= 0) ? 94.0F : 28.0F;
    if (ImGui::Selectable(
            display.c_str(), selected, ImGuiSelectableFlags_None,
            ImVec2(std::max(40.0F, ImGui::GetContentRegionAvail().x - reserve_w),
                   0.0F))) {
      select_source_take(idx);
      preview_sequence_mode_ = false;
    }
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
      const int payload_idx = idx;
      ImGui::SetDragDropPayload("SC_MEDIA_TAKE", &payload_idx,
                                sizeof(payload_idx));
      ImGui::Text("Insert %s (%s)", display.c_str(), badge);
      ImGui::EndDragDropSource();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("+")) {
      insert_take_at(idx, sequence_.clips().size(), idx >= 0);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Append full clip to Timeline V1");
    }
    if (idx >= 0) {
      ImGui::SameLine();
      if (ImGui::SmallButton("Ren")) {
        renaming_take_id_ = id;
        pending_delete_take_id_.clear();
        std::snprintf(rename_label_buf_, sizeof(rename_label_buf_), "%s",
                      label.c_str());
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Rename clip label");
      }
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Button,
                            ImVec4(0.48F, 0.16F, 0.16F, 0.90F));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(0.78F, 0.22F, 0.22F, 1.0F));
      if (ImGui::SmallButton("Del")) {
        pending_delete_take_id_ = id;
        renaming_take_id_.clear();
      }
      ImGui::PopStyleColor(2);
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Delete take files from disk");
      }
    }
    if (idx >= 0) {
      ImGui::TextDisabled(
          "   %s | %s | %s",
          format_timecode(Timestamp{static_cast<std::int64_t>(
                              std::llround(dur_sec * 1'000'000.0))})
              .c_str(),
          badge, format_bytes_human(byte_size).c_str());
    } else {
      ImGui::TextDisabled(
          "   %s | %s",
          format_timecode(Timestamp{static_cast<std::int64_t>(
                              std::llround(dur_sec * 1'000'000.0))})
              .c_str(),
          badge);
    }
    ImGui::PopID();
  };

  for (int t_idx = static_cast<int>(takes_.size()) - 1; t_idx >= 0; --t_idx) {
    const auto &t = takes_[static_cast<std::size_t>(t_idx)];
    const std::string badge =
        t.has_video ? ("MP4 " + std::to_string(t.video_height) + "p" +
                       (t.has_audio ? "+AAC" : ""))
                    : std::string{"Manifest"};
    draw_media_row(t_idx, t.id, t.label, t.duration_seconds, t.byte_size,
                   badge.c_str());
  }
  draw_media_row(-1, "demo-take-01", "Synthetic 60s", 60.0, 0ULL, "Built-in");

  ImGui::EndChild();
}

void DirectorUI::render_video_monitor_canvas(float max_w, float max_h) {
  float aspect = 16.0F / 9.0F;
  if (video_player_.has_valid_frame() && video_player_.texture_width() > 0 &&
      video_player_.texture_height() > 0) {
    aspect = static_cast<float>(video_player_.texture_width()) /
             static_cast<float>(video_player_.texture_height());
  }
  float view_w = std::max(160.0F, max_w);
  float view_h = view_w / aspect;
  if (view_h > max_h) {
    view_h = std::max(90.0F, max_h);
    view_w = view_h * aspect;
  }

  const float pad_x = std::max(0.0F, (max_w - view_w) * 0.5F);
  if (pad_x > 1.0F) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad_x);
  }

  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 p1(p0.x + view_w, p0.y + view_h);
  if (ImGui::InvisibleButton("##VideoViewport", ImVec2(view_w, view_h))) {
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    active.toggle_play_pause();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(p0, p1, true);
  dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 22, 255));

  auto draw_slate = [&](const ImVec2 &r0, const ImVec2 &r1,
                        const std::string &title, const std::string &sub,
                        const std::string &cam, Timestamp tc, float alpha_mul) {
    const ImVec4 accent = clip_accent_color(title + cam);
    dl->AddRectFilledMultiColor(
        r0, r1,
        vec4_to_u32(
            ImVec4(accent.x * 0.35F, accent.y * 0.35F, accent.z * 0.45F, 1.0F),
            alpha_mul),
        vec4_to_u32(ImVec4(0.08F, 0.10F, 0.14F, 1.0F), alpha_mul),
        vec4_to_u32(ImVec4(0.05F, 0.06F, 0.09F, 1.0F), alpha_mul),
        vec4_to_u32(
            ImVec4(accent.x * 0.25F, accent.y * 0.25F, accent.z * 0.35F, 1.0F),
            alpha_mul));

    // Motion horizon / crosshair synced to playhead seconds
    const double sec = static_cast<double>(tc.count()) / 1'000'000.0;
    const float cx = (r0.x + r1.x) * 0.5F +
                     static_cast<float>(std::sin(sec * 1.4)) * (view_w * 0.14F);
    const float cy = (r0.y + r1.y) * 0.5F +
                     static_cast<float>(std::cos(sec * 0.9)) * (view_h * 0.08F);
    const ImU32 grid_col =
        IM_COL32(220, 225, 235, static_cast<int>(55.0F * alpha_mul));
    dl->AddCircle(ImVec2(cx, cy), std::min(view_w, view_h) * 0.12F, grid_col,
                  24, 1.5F);
    dl->AddLine(ImVec2(cx - 14.0F, cy), ImVec2(cx + 14.0F, cy), grid_col, 1.2F);
    dl->AddLine(ImVec2(cx, cy - 14.0F), ImVec2(cx, cy + 14.0F), grid_col, 1.2F);

    const std::string tc_str = format_timecode(tc);
    dl->AddText(ImVec2(r0.x + 12.0F, r0.y + 10.0F),
                IM_COL32(245, 242, 230, static_cast<int>(240.0F * alpha_mul)),
                (title + "  [" + cam + "]").c_str());
    dl->AddText(ImVec2(r0.x + 12.0F, r0.y + 30.0F),
                IM_COL32(180, 195, 215, static_cast<int>(220.0F * alpha_mul)),
                sub.c_str());
    dl->AddText(ImVec2(r1.x - 95.0F, r1.y - 24.0F),
                IM_COL32(255, 220, 110, static_cast<int>(240.0F * alpha_mul)),
                tc_str.c_str());
  };

  if (!preview_sequence_mode_) {
    std::string title = "demo-take-01 (Synthetic)";
    std::string take_id_for_resolve;
    bool has_mp4 = false;
    if (selected_source_take_ >= 0 &&
        selected_source_take_ < static_cast<int>(takes_.size())) {
      const auto &t = takes_[static_cast<std::size_t>(selected_source_take_)];
      title = t.id + (t.label.empty() ? "" : " - " + t.label);
      take_id_for_resolve = t.id;
      has_mp4 = t.has_video;
    }
    const std::string cam = active_monitor_camera_id();
    bool is_real_angle = false;
    if (!take_id_for_resolve.empty()) {
      (void)resolve_camera_source(take_id_for_resolve, cam, &is_real_angle);
    }
    if (has_mp4 && video_player_.has_valid_frame()) {
      dl->AddImage(
          reinterpret_cast<ImTextureID>(video_player_.srv_texture_id()), p0,
          p1);
      dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 24.0F),
                        IM_COL32(10, 12, 16, 165));
      dl->AddText(
          ImVec2(p0.x + 10.0F, p0.y + 5.0F), IM_COL32(235, 245, 255, 245),
          ("SRC " + title + "  |  CAM: " + cam +
           (is_real_angle ? " [3D MP4]" : " [V-CAM]") + "  [" +
           video_player_.status_text() + "]")
              .c_str());
      dl->AddText(ImVec2(p1.x - 95.0F, p1.y - 24.0F),
                  IM_COL32(255, 220, 110, 240),
                  format_timecode(source_transport_.playhead()).c_str());
    } else {
      const char *sub =
          has_mp4
              ? "DECODING MP4..."
              : "MANIFEST ONLY - Press Shift+F6 in Skyrim to capture MP4 video";
      draw_slate(p0, p1, title, sub, cam, source_transport_.playhead(), 1.0F);
    }
  } else {
    const Timestamp ph = sequence_transport_.playhead();
    const auto samp = sequence_.sample(ph);
    if (!samp.has_value()) {
      dl->AddText(ImVec2(p0.x + view_w * 0.28F, p0.y + view_h * 0.46F),
                  IM_COL32(160, 165, 175, 220),
                  "PROGRAM EMPTY - Drag a take onto V1");
    } else {
      const std::string sub =
          "PROGRAM: " + samp->clip_id + (samp->muted ? " [MUTED]" : "") +
          (samp->active_transition != TransitionType::none
               ? (std::string{"  |  FX: "} +
                  transition_type_label(samp->active_transition))
               : std::string{});
      bool is_real_angle = false;
      const ExportCameraSource pgm_src = resolve_camera_source(
          samp->take_id, samp->camera_id, &is_real_angle);
      const bool has_mp4 = !pgm_src.mp4_path.empty();
      if (has_mp4 && video_player_.has_valid_frame()) {
        dl->AddImage(
            reinterpret_cast<ImTextureID>(video_player_.srv_texture_id()), p0,
            p1);
        dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 24.0F),
                          IM_COL32(10, 12, 16, 165));
        dl->AddText(
            ImVec2(p0.x + 10.0F, p0.y + 5.0F), IM_COL32(235, 245, 255, 245),
            (samp->take_id + "  [CAM: " + samp->camera_id +
             (is_real_angle ? " 3D" : " V-CAM") + "]  " + sub)
                .c_str());
        dl->AddText(ImVec2(p1.x - 95.0F, p1.y - 24.0F),
                    IM_COL32(255, 220, 110, 240), format_timecode(ph).c_str());
      } else {
        draw_slate(p0, p1, samp->take_id, sub, samp->camera_id,
                   samp->source_time, samp->opacity);

        // Procedural transition preview fallback when take has no MP4 frames
        // yet.
        const float p = std::clamp(samp->transition_progress, 0.0F, 1.0F);
        switch (samp->active_transition) {
        case TransitionType::fade_black: {
          const float black_alpha =
              samp->transition_is_outgoing ? p : (1.0F - p);
          dl->AddRectFilled(
              p0, p1,
              IM_COL32(0, 0, 0, static_cast<int>(black_alpha * 255.0F)));
          break;
        }
        case TransitionType::fade_white: {
          const float w_alpha = samp->transition_is_outgoing ? p : (1.0F - p);
          dl->AddRectFilled(
              p0, p1,
              IM_COL32(255, 255, 255, static_cast<int>(w_alpha * 255.0F)));
          break;
        }
        case TransitionType::dip_black: {
          const float dip_alpha =
              (p <= 0.5F) ? (p * 2.0F) : ((1.0F - p) * 2.0F);
          dl->AddRectFilled(
              p0, p1, IM_COL32(0, 0, 0, static_cast<int>(dip_alpha * 255.0F)));
          break;
        }
        case TransitionType::cross_dissolve: {
          if (!samp->blend_partner_take_id.empty()) {
            const float partner_alpha =
                samp->transition_is_outgoing ? p : (1.0F - p);
            draw_slate(p0, p1, samp->blend_partner_take_id,
                       "CROSS DISSOLVE BLEND", samp->camera_id,
                       samp->blend_partner_source_time, partner_alpha);
          }
          break;
        }
        case TransitionType::wipe_left:
        case TransitionType::wipe_right: {
          const float split_t = samp->transition_is_outgoing ? p : (1.0F - p);
          const float split_x =
              (samp->active_transition == TransitionType::wipe_left)
                  ? (p0.x + view_w * split_t)
                  : (p1.x - view_w * split_t);
          const ImVec2 w0 =
              (samp->active_transition == TransitionType::wipe_left)
                  ? p0
                  : ImVec2(split_x, p0.y);
          const ImVec2 w1 =
              (samp->active_transition == TransitionType::wipe_left)
                  ? ImVec2(split_x, p1.y)
                  : p1;
          dl->PushClipRect(w0, w1, true);
          if (!samp->blend_partner_take_id.empty()) {
            draw_slate(p0, p1, samp->blend_partner_take_id, "WIPE PARTNER",
                       samp->camera_id, samp->blend_partner_source_time, 1.0F);
          } else {
            dl->AddRectFilled(w0, w1, IM_COL32(0, 0, 0, 235));
          }
          dl->PopClipRect();
          dl->AddLine(ImVec2(split_x, p0.y), ImVec2(split_x, p1.y),
                      IM_COL32(255, 230, 120, 220), 2.0F);
          break;
        }
        case TransitionType::none:
        default:
          break;
        }
      }
    }
  }

  if (show_safe_guides_) {
    const float mx = view_w * 0.05F;
    const float my = view_h * 0.05F;
    dl->AddRect(ImVec2(p0.x + mx, p0.y + my), ImVec2(p1.x - mx, p1.y - my),
                IM_COL32(255, 255, 255, 45));
  }
  dl->AddRect(p0, p1, IM_COL32(95, 110, 135, 200), 0.0F, 0, 1.5F);
  dl->PopClipRect();
}

void DirectorUI::render_video_monitor_pane(float pane_height,
                                           bool allow_popout_btn) {
  if (!ImGui::BeginChild("NleVideoMonitor", ImVec2(0.0F, pane_height), true)) {
    ImGui::EndChild();
    return;
  }
  int mode = preview_sequence_mode_ ? 1 : 0;
  if (ImGui::RadioButton("Source", &mode, 0)) {
    preview_sequence_mode_ = false;
  }
  ImGui::SameLine();
  if (ImGui::RadioButton("Program (Timeline)", &mode, 1)) {
    preview_sequence_mode_ = true;
  }
  ImGui::SameLine();
  ImGui::Checkbox("Safe Guides", &show_safe_guides_);
  if (allow_popout_btn) {
    ImGui::SameLine();
    if (ImGui::SmallButton(popout_monitor_ ? "Dock Monitor" : "Pop-Out")) {
      popout_monitor_ = !popout_monitor_;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("S")) {
      monitor_size_preset_ = 0;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("M")) {
      monitor_size_preset_ = 1;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("L")) {
      monitor_size_preset_ = 2;
    }
  }

  ImGui::SameLine();
  bool audio_on = !monitor_muted_;
  if (ImGui::Checkbox("Monitor Audio", &audio_on)) {
    monitor_muted_ = !audio_on;
    if (monitor_muted_) {
      audio_playback_.stop();
    }
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Play live 48 kHz WASAPI monitor audio during 1x forward playback");
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(86.0F);
  float mon_vol_pct = monitor_volume_ * 100.0F;
  if (ImGui::SliderFloat("##MonitorVol", &mon_vol_pct, 0.0F, 150.0F,
                         "Vol %.0f%%")) {
    monitor_volume_ = std::clamp(mon_vol_pct / 100.0F, 0.0F, 1.5F);
  }
  {
    const StereoPeakLevels mon_peaks = audio_playback_.current_peak_levels();
    const float peak_l = monitor_muted_ ? 0.0F : std::clamp(mon_peaks.left, 0.0F, 1.0F);
    const float peak_r = monitor_muted_ ? 0.0F : std::clamp(mon_peaks.right, 0.0F, 1.0F);
    ImGui::SameLine();
    const float meter_h = ImGui::GetFrameHeight();
    const ImVec2 meter_size(48.0F, meter_h);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + meter_size.x, p0.y + meter_size.y);
    ImGui::Dummy(meter_size);
    if (ImDrawList *dl = ImGui::GetWindowDrawList()) {
      dl->AddRectFilled(p0, p1, IM_COL32(18, 20, 26, 220), 3.0F);
      dl->AddRect(p0, p1, IM_COL32(72, 78, 92, 200), 3.0F);
      const float inner_w = std::max(1.0F, meter_size.x - 4.0F);
      const float bar_h = std::max(2.0F, (meter_size.y - 6.0F) * 0.5F);
      const auto bar_col = [](float v) noexcept -> ImU32 {
        if (v >= 0.92F) {
          return IM_COL32(235, 64, 52, 250);
        }
        if (v >= 0.72F) {
          return IM_COL32(236, 186, 54, 240);
        }
        return IM_COL32(62, 200, 108, 240);
      };
      const ImVec2 l0(p0.x + 2.0F, p0.y + 2.0F);
      const ImVec2 r0(p0.x + 2.0F, p0.y + 4.0F + bar_h);
      if (peak_l > 0.002F) {
        dl->AddRectFilled(l0, ImVec2(l0.x + inner_w * peak_l, l0.y + bar_h),
                          bar_col(peak_l), 1.0F);
      }
      if (peak_r > 0.002F) {
        dl->AddRectFilled(r0, ImVec2(r0.x + inner_w * peak_r, r0.y + bar_h),
                          bar_col(peak_r), 1.0F);
      }
    }
    if (ImGui::IsItemHovered()) {
      const float db_l =
          (peak_l > 1.0e-4F) ? (20.0F * std::log10(peak_l)) : -96.0F;
      const float db_r =
          (peak_r > 1.0e-4F) ? (20.0F * std::log10(peak_r)) : -96.0F;
      ImGui::SetTooltip("Live Stereo Output (L: %.1f dBFS | R: %.1f dBFS)",
                        static_cast<double>(db_l), static_cast<double>(db_r));
    }
  }

  // Filmmaker Multi-Camera View Switcher Bar
  {
    std::string highlighted_cam = active_monitor_camera_id();
    std::string cur_take_id;
    bool cur_has_replay_v2 = false;
    int cur_take_idx = selected_source_take_;
    if (preview_sequence_mode_) {
      if (const auto seq_samp =
              sequence_.sample(sequence_transport_.playhead());
          seq_samp.has_value()) {
        highlighted_cam = seq_samp->camera_id;
        cur_take_id = seq_samp->take_id;
        cur_take_idx = -1;
        for (int ti = 0; ti < static_cast<int>(takes_.size()); ++ti) {
          if (takes_[static_cast<std::size_t>(ti)].id == cur_take_id) {
            cur_take_idx = ti;
            cur_has_replay_v2 =
                takes_[static_cast<std::size_t>(ti)].has_screplay_v2;
            break;
          }
        }
      }
    } else if (selected_source_take_ >= 0 &&
               selected_source_take_ < static_cast<int>(takes_.size())) {
      const auto &src_take =
          takes_[static_cast<std::size_t>(selected_source_take_)];
      cur_take_id = src_take.id;
      cur_has_replay_v2 = src_take.has_screplay_v2;
    }

    ImGui::TextDisabled("Cameras:");
    if (!profiles_.empty()) {
      const int p_idx = std::clamp(
          selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
      const auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
      for (int r = 0; r < static_cast<int>(rigs.size()); ++r) {
        const auto &rig = rigs[static_cast<std::size_t>(r)];
        bool is_real_angle = false;
        if (!cur_take_id.empty()) {
          (void)resolve_camera_source(cur_take_id, rig.id, &is_real_angle);
        }
        const bool is_active_cam = (rig.id == highlighted_cam);
        ImVec4 btn_col = is_active_cam
                             ? ImVec4(0.78F, 0.56F, 0.16F, 1.0F)
                             : (is_real_angle
                                    ? ImVec4(0.18F, 0.42F, 0.34F, 1.0F)
                                    : ImVec4(0.22F, 0.26F, 0.34F, 1.0F));
        ImVec4 btn_hov = is_active_cam
                             ? ImVec4(0.90F, 0.68F, 0.24F, 1.0F)
                             : ImVec4(btn_col.x + 0.12F, btn_col.y + 0.12F,
                                      btn_col.z + 0.12F, 1.0F);
        ImGui::SameLine();
        ImGui::PushID(r);
        ImGui::PushStyleColor(ImGuiCol_Button, btn_col);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn_hov);
        const std::string btn_lbl = "[" + std::to_string(r + 1) + "] " +
                                    rig.id + (is_real_angle ? " *" : "");
        if (ImGui::SmallButton(btn_lbl.c_str())) {
          select_monitor_camera(r);
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip(
              "%s | FOV %.0f deg | Anchor: %s\n%s", rig.role.c_str(),
              static_cast<double>(rig.fov_degrees), rig.anchor.c_str(),
              is_real_angle
                  ? "Real 3D MP4 recorded for this angle"
                  : "Virtual FOV crop preview (click Shoot 3D or Link to attach real angle MP4)");
        }
        ImGui::PopID();
      }
    }

    if (preview_sequence_mode_) {
      ImGui::SameLine();
      ImGui::Checkbox("Live Cut", &live_cut_on_cam_switch_);
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "When enabled, clicking a camera splits the timeline at the playhead and cuts directly to that camera");
      }
    }

    ImGui::SameLine();
    ImGui::Checkbox("Live Cam", &live_camera_preview_);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Move Skyrim's 3D camera live to the selected rig");
    }

    ImGui::SameLine();
    const bool can_shoot_3d =
        !cur_take_id.empty() &&
        (capture_clock_.state() != CaptureState::recording);
    ImGui::BeginDisabled(!can_shoot_3d);
    if (ImGui::SmallButton("Shoot 3D")) {
      (void)start_angle_pass_recording(cur_take_id, active_monitor_camera_id(),
                                       cur_has_replay_v2);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "Record a real 3D Skyrim camera pass for the active camera on '%s'%s",
          cur_take_id.empty() ? "take" : cur_take_id.c_str(),
          cur_has_replay_v2 ? " (with .screplay v2 actor replay)" : "");
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(cur_take_idx < 0);
    if (ImGui::SmallButton("Link...")) {
      ImGui::OpenPopup("LinkCamAnglePopup");
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("LinkCamAnglePopup")) {
      const std::string target_cam = active_monitor_camera_id();
      ImGui::Text("Link MP4 to '%s' (%s):", target_cam.c_str(),
                  cur_take_id.c_str());
      ImGui::Separator();
      for (int ti = 0; ti < static_cast<int>(takes_.size()); ++ti) {
        const auto &cand = takes_[static_cast<std::size_t>(ti)];
        if (!cand.has_video || cand.mp4_path.empty()) {
          continue;
        }
        const std::string item_lbl =
            cand.id + (cand.label.empty() ? "" : (" - " + cand.label));
        if (ImGui::Selectable(item_lbl.c_str())) {
          link_take_to_camera_angle(cur_take_idx, target_cam, cand.mp4_path);
          ImGui::CloseCurrentPopup();
        }
      }
      ImGui::EndPopup();
    }
  }

  const float transport_reserve = 82.0F;
  const float canvas_h =
      std::max(100.0F, ImGui::GetContentRegionAvail().y - transport_reserve);
  render_video_monitor_canvas(ImGui::GetContentRegionAvail().x, canvas_h);

  auto &active =
      preview_sequence_mode_ ? sequence_transport_ : source_transport_;
  const double fps = static_cast<double>(settings_.export_config.fps);

  float pos_sec = static_cast<float>(active.playhead().count()) / 1'000'000.0F;
  const float dur_sec =
      static_cast<float>(active.duration().count()) / 1'000'000.0F;
  ImGui::SetNextItemWidth(-1.0F);
  if (ImGui::SliderFloat("##MonScrub", &pos_sec, 0.0F,
                         std::max(0.001F, dur_sec), "%.2f s")) {
    active.press_k();
    active.seek(Timestamp{static_cast<std::int64_t>(
        std::llround(static_cast<double>(pos_sec) * 1'000'000.0))});
  }

  const bool k_held = (GetAsyncKeyState('K') & 0x8000) != 0;
  if (ImGui::Button("|<<")) {
    active.press_k();
    active.seek(Timestamp::zero());
  }
  ImGui::SameLine();
  if (ImGui::Button("J")) {
    active.press_j(k_held);
  }
  ImGui::SameLine();
  if (ImGui::Button("K")) {
    active.press_k();
  }
  ImGui::SameLine();
  if (ImGui::Button("L")) {
    active.press_l(k_held);
  }
  ImGui::SameLine();
  if (ImGui::Button("-1F")) {
    active.step_frames(-1, fps);
  }
  ImGui::SameLine();
  if (ImGui::Button("+1F")) {
    active.step_frames(1, fps);
  }
  ImGui::SameLine();
  if (ImGui::Button("Space")) {
    active.toggle_play_pause();
  }
  ImGui::SameLine();
  if (ImGui::Button(">>|")) {
    active.press_k();
    active.seek(active.duration());
  }
  if (!preview_sequence_mode_) {
    ImGui::SameLine();
    if (ImGui::Button("I")) {
      source_transport_.mark_in();
    }
    ImGui::SameLine();
    if (ImGui::Button("O")) {
      source_transport_.mark_out();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68F, 0.48F, 0.14F, 1.0F));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(0.84F, 0.62F, 0.22F, 1.0F));
    if (ImGui::Button("A: Cut & Continue")) {
      append_cut_and_continue();
    }
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "Append [In .. Playhead] on the selected Camera to Timeline V1 and advance In to Playhead so you can switch cameras and keep cutting");
    }
  }
  ImGui::SameLine();
  ImGui::Text("%s / %s [%s]", format_timecode(active.playhead()).c_str(),
              format_timecode(active.duration()).c_str(),
              active.status_label().c_str());

  ImGui::EndChild();
}

void DirectorUI::render_clip_inspector() {
  if (ImGui::Button("C: Split")) {
    preview_sequence_mode_ = true;
    split_selected_at_playhead();
  }
  ImGui::SameLine();
  if (ImGui::Button("Dup")) {
    duplicate_selected_clip();
  }
  ImGui::SameLine();
  if (ImGui::Button("Del")) {
    delete_selected_clip();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(undo_stack_.empty());
  if (ImGui::Button("Undo")) {
    undo_edit();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(redo_stack_.empty());
  if (ImGui::Button("Redo")) {
    redo_edit();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110.0F);
  ImGui::SliderFloat("Zoom", &timeline_zoom_px_per_sec_, 20.0F, 240.0F,
                     "%.0f px/s");
  ImGui::SameLine();
  ImGui::Checkbox("Snap", &timeline_snap_);
  ImGui::SameLine();
  if (ImGui::Button("Save Proj")) {
    save_project_file();
  }
  ImGui::SameLine();
  if (ImGui::Button("Load Proj")) {
    load_project_file();
  }

  if (selected_clip_ < 0 ||
      selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
    ImGui::TextDisabled("Select or right-click a timeline clip to edit speed, "
                        "volume, and Start/End transitions.");
    return;
  }

  const EditClip clip =
      sequence_.clips()[static_cast<std::size_t>(selected_clip_)];
  float trim_range[2] = {
      static_cast<float>(clip.source_in.count()) / 1'000'000.0F,
      static_cast<float>(clip.source_out.count()) / 1'000'000.0F};
  const float max_s =
      static_cast<float>(clip.take_duration.count()) / 1'000'000.0F;

  float speed = static_cast<float>(clip.speed);
  float opacity = clip.opacity;
  float volume = clip.volume;
  bool muted = clip.muted;
  int in_fx = transition_index(clip.transition_in.type);
  float in_fx_s =
      static_cast<float>(clip.transition_in.duration.count()) / 1'000'000.0F;
  int out_fx = transition_index(clip.transition_out.type);
  float out_fx_s =
      static_cast<float>(clip.transition_out.duration.count()) / 1'000'000.0F;

  bool trim_changed = false;
  bool props_changed = false;
  std::string selected_cam = clip.camera_id;

  ImGui::SetNextItemWidth(160.0F);
  if (ImGui::DragFloat2("In/Out", trim_range, 0.1F, 0.0F, max_s, "%.2fs")) {
    trim_changed = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110.0F);
  if (ImGui::BeginCombo("Cam", selected_cam.c_str())) {
    if (!profiles_.empty()) {
      const int p_idx = std::clamp(
          selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
      for (const auto &rig : profiles_[static_cast<std::size_t>(p_idx)].rigs) {
        const bool is_cur = (rig.id == selected_cam);
        if (ImGui::Selectable(rig.id.c_str(), is_cur)) {
          selected_cam = rig.id;
          props_changed = true;
        }
        if (is_cur) {
          ImGui::SetItemDefaultFocus();
        }
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0F);
  if (ImGui::SliderFloat("Spd", &speed, 0.25F, 4.0F, "%.2fx")) {
    props_changed = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(76.0F);
  if (ImGui::SliderFloat("Opac", &opacity, 0.0F, 1.0F, "%.2f")) {
    props_changed = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(76.0F);
  if (ImGui::SliderFloat("Vol", &volume, 0.0F, 2.0F, "%.2f")) {
    props_changed = true;
  }
  ImGui::SameLine();
  if (ImGui::Checkbox("Mute", &muted)) {
    props_changed = true;
  }

  const char *fx_names[]{
      "Cut",       "Fade Black", "Fade White", "Cross Dissolve",
      "Dip Black", "Wipe Left",  "Wipe Right"};
  ImGui::SetNextItemWidth(130.0F);
  if (ImGui::Combo("Start FX", &in_fx, fx_names,
                   static_cast<int>(kTransitionOptions.size()))) {
    if (in_fx > 0 && in_fx_s <= 0.05F) {
      in_fx_s = 0.5F;
    }
    props_changed = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::SliderFloat("##InDur", &in_fx_s, 0.0F, 3.0F, "%.2fs")) {
    props_changed = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(130.0F);
  if (ImGui::Combo("End FX", &out_fx, fx_names,
                   static_cast<int>(kTransitionOptions.size()))) {
    if (out_fx > 0 && out_fx_s <= 0.05F) {
      out_fx_s = 0.5F;
    }
    props_changed = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::SliderFloat("##OutDur", &out_fx_s, 0.0F, 3.0F, "%.2fs")) {
    props_changed = true;
  }

  if (trim_changed) {
    const auto new_in = Timestamp{static_cast<std::int64_t>(
        std::llround(static_cast<double>(trim_range[0]) * 1'000'000.0))};
    const auto new_out = Timestamp{static_cast<std::int64_t>(
        std::llround(static_cast<double>(trim_range[1]) * 1'000'000.0))};
    if (new_in >= Timestamp::zero() && new_out > new_in &&
        new_out <= clip.take_duration) {
      push_undo_state();
      sequence_.trim(clip.id, new_in, new_out);
      sync_sequence_transport();
    }
  }
  if (props_changed) {
    push_undo_state();
    const TransitionSpec t_in{
        kTransitionOptions[static_cast<std::size_t>(in_fx)].type,
        Timestamp{static_cast<std::int64_t>(
            std::llround(static_cast<double>(in_fx_s) * 1'000'000.0))}};
    const TransitionSpec t_out{
        kTransitionOptions[static_cast<std::size_t>(out_fx)].type,
        Timestamp{static_cast<std::int64_t>(
            std::llround(static_cast<double>(out_fx_s) * 1'000'000.0))}};
    sequence_.update_clip_properties(clip.id, static_cast<double>(speed),
                                     opacity, volume, muted, t_in, t_out,
                                     selected_cam);
    sync_sequence_transport();
  }
}

void DirectorUI::render_visual_timeline(float timeline_height) {
  constexpr float kHeaderW = 58.0F;
  constexpr float kRulerH = 22.0F;
  constexpr float kGap = 4.0F;
  const float lane_budget = std::max(90.0F, timeline_height - kRulerH - 24.0F);
  const float kV1H = std::round(lane_budget * 0.64F);
  const float kA1H = std::max(28.0F, lane_budget - kV1H - kGap * 2.0F);

  if (!ImGui::BeginTable("TimelineLayout", 2, ImGuiTableFlags_BordersInnerV)) {
    return;
  }
  ImGui::TableSetupColumn("Hdr", ImGuiTableColumnFlags_WidthFixed, kHeaderW);
  ImGui::TableSetupColumn("Track", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableNextRow();

  ImGui::TableSetColumnIndex(0);
  ImGui::BeginChild("TrackHdrs", ImVec2(kHeaderW, timeline_height), false);
  ImGui::Dummy(ImVec2(1.0F, kRulerH));
  ImGui::Button("V1 VID", ImVec2(kHeaderW - 6.0F, kV1H));
  ImGui::Button("A1 AUD", ImVec2(kHeaderW - 6.0F, kA1H));
  ImGui::EndChild();

  ImGui::TableSetColumnIndex(1);
  if (ImGui::BeginChild("TimelineCanvasScroll", ImVec2(0.0F, timeline_height),
                        true, ImGuiWindowFlags_HorizontalScrollbar)) {
    const ImGuiIO &tio = ImGui::GetIO();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        tio.KeyCtrl && std::abs(tio.MouseWheel) > 0.01F) {
      timeline_zoom_px_per_sec_ = std::clamp(
          timeline_zoom_px_per_sec_ + tio.MouseWheel * 12.0F, 20.0F, 240.0F);
    }
    const float px_per_sec = timeline_zoom_px_per_sec_;
    const float seq_sec =
        static_cast<float>(sequence_.duration().count()) / 1'000'000.0F;
    const float view_w = ImGui::GetContentRegionAvail().x;
    const float canvas_w = std::max(view_w, (seq_sec + 8.0F) * px_per_sec);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();

    // Ruler strip (click/drag to scrub Timeline Playhead)
    const ImVec2 ruler_p0 = origin;
    const ImVec2 ruler_p1(origin.x + canvas_w, origin.y + kRulerH);
    dl->AddRectFilled(ruler_p0, ruler_p1, IM_COL32(28, 31, 38, 255));
    ImGui::SetCursorScreenPos(ruler_p0);
    ImGui::InvisibleButton("##TimelineRuler", ImVec2(canvas_w, kRulerH));
    if (ImGui::IsItemActivated()) {
      ruler_scrubbing_ = true;
      preview_sequence_mode_ = true;
    }
    if (ruler_scrubbing_ && ImGui::IsMouseDown(0)) {
      const float local_x =
          std::clamp(ImGui::GetMousePos().x - origin.x, 0.0F, canvas_w);
      sequence_transport_.press_k();
      sequence_transport_.seek(Timestamp{static_cast<std::int64_t>(std::llround(
          static_cast<double>(local_x / px_per_sec) * 1'000'000.0))});
    }
    if (!ImGui::IsMouseDown(0)) {
      ruler_scrubbing_ = false;
    }

    const int step_s =
        (px_per_sec >= 80.0F) ? 1 : ((px_per_sec >= 40.0F) ? 2 : 5);
    const int max_s = static_cast<int>(std::ceil(canvas_w / px_per_sec));
    for (int s = 0; s <= max_s; s += step_s) {
      const float x = origin.x + static_cast<float>(s) * px_per_sec;
      dl->AddLine(ImVec2(x, ruler_p1.y - 8.0F), ImVec2(x, ruler_p1.y),
                  IM_COL32(150, 160, 175, 200));
      char lbl[16]{};
      std::snprintf(lbl, sizeof(lbl), "%02d:%02d", s / 60, s % 60);
      dl->AddText(ImVec2(x + 3.0F, ruler_p0.y + 3.0F),
                  IM_COL32(180, 185, 195, 220), lbl);
    }

    const ImVec2 v1_p0(origin.x, ruler_p1.y + kGap);
    const ImVec2 v1_p1(origin.x + canvas_w, v1_p0.y + kV1H);
    const ImVec2 a1_p0(origin.x, v1_p1.y + kGap);
    const ImVec2 a1_p1(origin.x + canvas_w, a1_p0.y + kA1H);

    dl->AddRectFilled(v1_p0, v1_p1, IM_COL32(20, 22, 28, 255));
    dl->AddRectFilled(a1_p0, a1_p1, IM_COL32(18, 24, 24, 255));

    // V1 Drop target (allows overlap so clip widgets on top still respond)
    ImGui::SetCursorScreenPos(v1_p0);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##V1DropLane", ImVec2(canvas_w, kV1H));
    if (ImGui::BeginDragDropTarget()) {
      const auto &ends = sequence_.clip_ends();
      const float drop_x = ImGui::GetMousePos().x - origin.x;
      std::size_t insert_idx = ends.size();
      float marker_x = origin.x + seq_sec * px_per_sec;
      for (std::size_t i = 0; i < ends.size(); ++i) {
        const float prev_x = (i == 0)
                                 ? 0.0F
                                 : (static_cast<float>(ends[i - 1].count()) /
                                    1'000'000.0F * px_per_sec);
        const float end_x =
            static_cast<float>(ends[i].count()) / 1'000'000.0F * px_per_sec;
        const float mid_x = (prev_x + end_x) * 0.5F;
        if (drop_x < mid_x) {
          insert_idx = i;
          marker_x = origin.x + prev_x;
          break;
        }
      }
      dl->AddLine(ImVec2(marker_x, v1_p0.y), ImVec2(marker_x, a1_p1.y),
                  IM_COL32(255, 220, 90, 255), 3.0F);
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload("SC_MEDIA_TAKE")) {
        if (payload->DataSize == sizeof(int)) {
          const int take_idx = *static_cast<const int *>(payload->Data);
          insert_take_at(take_idx, insert_idx, take_idx >= 0);
        }
      }
      ImGui::EndDragDropTarget();
    }

    // Snapshot clips before drawing so mutation on drag/delete is safe.
    const auto clips_copy = sequence_.clips();
    const auto ends_copy = sequence_.clip_ends();
    const float playhead_sec =
        static_cast<float>(sequence_transport_.playhead().count()) /
        1'000'000.0F;
    const float playhead_x = origin.x + playhead_sec * px_per_sec;

    for (std::size_t i = 0; i < clips_copy.size(); ++i) {
      const auto &clip = clips_copy[i];
      const Timestamp start_us =
          (i == 0) ? Timestamp::zero() : ends_copy[i - 1];
      const Timestamp end_us = ends_copy[i];
      const float x0 =
          origin.x +
          (static_cast<float>(start_us.count()) / 1'000'000.0F) * px_per_sec;
      const float x1 =
          origin.x +
          (static_cast<float>(end_us.count()) / 1'000'000.0F) * px_per_sec;
      const float cw = std::max(14.0F, x1 - x0);
      const float handle_w = std::min(8.0F, cw * 0.22F);

      const bool is_sel = (static_cast<int>(i) == selected_clip_);
      const ImVec4 base_col = clip_accent_color(clip.take_id + clip.camera_id);

      // Video block + Audio block
      const ImVec2 c0(x0 + 1.0F, v1_p0.y + 3.0F);
      const ImVec2 c1(x0 + cw - 1.0F, v1_p1.y - 3.0F);
      dl->AddRectFilled(c0, c1, vec4_to_u32(base_col, 0.85F), 4.0F);
      dl->AddRect(c0, c1,
                  is_sel ? IM_COL32(255, 225, 110, 255)
                         : IM_COL32(255, 255, 255, 70),
                  4.0F, 0, is_sel ? 2.0F : 1.0F);

      // Diagonal transition wedges
      if (clip.transition_in.type != TransitionType::none &&
          clip.transition_in.duration.count() > 0) {
        const float fx_w =
            std::min(cw * 0.5F,
                     (static_cast<float>(clip.transition_in.duration.count()) /
                      1'000'000.0F) *
                         px_per_sec);
        dl->AddTriangleFilled(c0, ImVec2(c0.x + fx_w, c0.y), ImVec2(c0.x, c1.y),
                              IM_COL32(255, 255, 255, 95));
      }
      if (clip.transition_out.type != TransitionType::none &&
          clip.transition_out.duration.count() > 0) {
        const float fx_w =
            std::min(cw * 0.5F,
                     (static_cast<float>(clip.transition_out.duration.count()) /
                      1'000'000.0F) *
                         px_per_sec);
        dl->AddTriangleFilled(ImVec2(c1.x - fx_w, c0.y), c1, ImVec2(c1.x, c1.y),
                              IM_COL32(255, 255, 255, 95));
      }

      // Audio waveform representation in A1
      const ImVec2 a0(x0 + 1.0F, a1_p0.y + 3.0F);
      const ImVec2 a1(x0 + cw - 1.0F, a1_p1.y - 3.0F);
      const TakeRecord *clip_take = nullptr;
      for (const auto &t : takes_) {
        if (t.id == clip.take_id) {
          clip_take = &t;
          break;
        }
      }
      const bool real_video_no_audio =
          (clip_take != nullptr && clip_take->has_video &&
           !clip_take->has_audio);
      dl->AddRectFilled(a0, a1,
                        (clip.muted || real_video_no_audio)
                            ? IM_COL32(70, 70, 75, 180)
                            : IM_COL32(36, 98, 86, 210),
                        3.0F);
      if (!clip.muted && cw > 18.0F) {
        const float mid_y = (a0.y + a1.y) * 0.5F;
        const float max_bar_h = std::max(4.0F, (a1.y - a0.y) - 6.0F);
        const float vol_scale = std::clamp(clip.volume, 0.0F, 1.6F);
        if (clip_take != nullptr && !clip_take->waveform_peaks.empty() &&
            clip_take->duration_seconds > 0.0) {
          const double src_in_s =
              static_cast<double>(clip.source_in.count()) / 1'000'000.0;
          const double src_out_s =
              static_cast<double>(clip.source_out.count()) / 1'000'000.0;
          const float span_px = std::max(1.0F, (a1.x - 4.0F) - (a0.x + 4.0F));
          for (float wx = a0.x + 4.0F; wx < a1.x - 4.0F; wx += 4.0F) {
            const float u = (wx - (a0.x + 4.0F)) / span_px;
            const double t_s =
                src_in_s + (src_out_s - src_in_s) * static_cast<double>(u);
            const double frac =
                std::clamp(t_s / clip_take->duration_seconds, 0.0, 0.999);
            const std::size_t peak_idx = static_cast<std::size_t>(
                frac * static_cast<double>(clip_take->waveform_peaks.size()));
            const float peak = clip_take->waveform_peaks[std::min(
                peak_idx, clip_take->waveform_peaks.size() - 1ULL)];
            const float bar_h = std::max(2.0F, peak * max_bar_h * vol_scale);
            dl->AddLine(ImVec2(wx, mid_y - bar_h * 0.5F),
                        ImVec2(wx, mid_y + bar_h * 0.5F),
                        IM_COL32(130, 235, 190, 215), 1.5F);
          }
        } else if (real_video_no_audio) {
          dl->AddLine(ImVec2(a0.x + 4.0F, mid_y), ImVec2(a1.x - 4.0F, mid_y),
                      IM_COL32(150, 155, 165, 140), 1.0F);
          if (cw > 64.0F) {
            dl->AddText(ImVec2(a0.x + 6.0F, a0.y + 4.0F),
                        IM_COL32(175, 180, 190, 180), "No audio");
          }
        } else {
          for (float wx = a0.x + 4.0F; wx < a1.x - 4.0F; wx += 5.0F) {
            const float bar_h =
                4.0F +
                std::fmod(wx * 3.7F + static_cast<float>(i * 11), 16.0F) *
                    std::clamp(clip.volume, 0.2F, 1.4F) * 0.65F;
            dl->AddLine(ImVec2(wx, mid_y - bar_h * 0.5F),
                        ImVec2(wx, mid_y + bar_h * 0.5F),
                        IM_COL32(130, 235, 190, 190), 1.5F);
          }
        }
      }

                      dl->PushClipRect(c0, c1, true);
                      const std::string clip_title =
                          (clip.label.empty() ? clip.take_id : clip.label) +
                          " [" + clip.camera_id + "]";
                      dl->AddText(ImVec2(c0.x + 6.0F, c0.y + 6.0F),
                                  IM_COL32(250, 250, 250, 245),
                                  clip_title.c_str());
                      dl->AddText(ImVec2(c0.x + 6.0F, c0.y + 24.0F),
                                  IM_COL32(225, 230, 240, 200),
                                  format_timecode(clip_timeline_duration(clip))
                                      .c_str());
                      dl->PopClipRect();

                      ImGui::PushID(static_cast<int>(i));

                      // Left trim handle
                      ImGui::SetCursorScreenPos(ImVec2(x0, v1_p0.y));
                      ImGui::InvisibleButton("##TrimL", ImVec2(handle_w, kV1H));
                      if (ImGui::IsItemHovered() ||
                          (timeline_drag_mode_ == TimelineDragMode::trim_left &&
                           drag_clip_id_ == clip.id)) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                      }
                      if (ImGui::IsItemActivated()) {
                        selected_clip_ = static_cast<int>(i);
                        timeline_drag_mode_ = TimelineDragMode::trim_left;
                        drag_clip_id_ = clip.id;
                        drag_initial_in_ = clip.source_in;
                        drag_start_mouse_x_ = ImGui::GetMousePos().x;
                        push_undo_state();
                      }

                      // Body (select, reorder drag, right-click context menu)
                      const float body_w = std::max(4.0F, cw - 2.0F * handle_w);
                      ImGui::SetCursorScreenPos(ImVec2(x0 + handle_w, v1_p0.y));
                      ImGui::InvisibleButton("##ClipBody",
                                             ImVec2(body_w, kV1H));
                      if (ImGui::IsItemClicked(0) || ImGui::IsItemClicked(1)) {
                        selected_clip_ = static_cast<int>(i);
                        preview_sequence_mode_ = true;
                      }
                      if (ImGui::IsItemActivated()) {
                        timeline_drag_mode_ = TimelineDragMode::reorder;
                        drag_clip_id_ = clip.id;
                        drag_target_index_ = i;
                      }

                      if (ImGui::BeginPopupContextItem("##ClipCtx")) {
                        selected_clip_ = static_cast<int>(i);
                        if (ImGui::MenuItem("Split at Playhead (C)")) {
                          preview_sequence_mode_ = true;
                          split_selected_at_playhead();
                        }
                        if (ImGui::MenuItem("Duplicate Clip (Ctrl+D)")) {
                          duplicate_selected_clip();
                        }
                        ImGui::Separator();
                        auto apply_fx = [&](TransitionType in_t, Timestamp in_d,
                                            TransitionType out_t,
                                            Timestamp out_d) {
                          push_undo_state();
                          sequence_.update_clip_properties(
                              clip.id, clip.speed, clip.opacity, clip.volume,
                              clip.muted, {in_t, in_d}, {out_t, out_d});
                          sync_sequence_transport();
                        };
                        if (ImGui::MenuItem("Fade In (Black 0.5s)")) {
                          apply_fx(TransitionType::fade_black,
                                   std::chrono::milliseconds{500},
                                   clip.transition_out.type,
                                   clip.transition_out.duration);
                        }
                        if (ImGui::MenuItem("Fade Out (Black 0.5s)")) {
                          apply_fx(clip.transition_in.type,
                                   clip.transition_in.duration,
                                   TransitionType::fade_black,
                                   std::chrono::milliseconds{500});
                        }
                        if (ImGui::MenuItem("Cross Dissolve In (0.5s)")) {
                          apply_fx(TransitionType::cross_dissolve,
                                   std::chrono::milliseconds{500},
                                   clip.transition_out.type,
                                   clip.transition_out.duration);
                        }
                        if (ImGui::MenuItem("Dip to Black Out (0.6s)")) {
                          apply_fx(clip.transition_in.type,
                                   clip.transition_in.duration,
                                   TransitionType::dip_black,
                                   std::chrono::milliseconds{600});
                        }
                        if (ImGui::MenuItem("Wipe Left In (0.5s)")) {
                          apply_fx(TransitionType::wipe_left,
                                   std::chrono::milliseconds{500},
                                   clip.transition_out.type,
                                   clip.transition_out.duration);
                        }
                        if (ImGui::MenuItem("Clear Transitions")) {
                          apply_fx(TransitionType::none, Timestamp::zero(),
                                   TransitionType::none, Timestamp::zero());
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("Delete Clip (Del)")) {
                          delete_selected_clip();
                        }
                        ImGui::EndPopup();
                      }

                      // Right trim handle
                      ImGui::SetCursorScreenPos(
                          ImVec2(x0 + cw - handle_w, v1_p0.y));
                      ImGui::InvisibleButton("##TrimR", ImVec2(handle_w, kV1H));
                      if (ImGui::IsItemHovered() ||
                          (timeline_drag_mode_ ==
                               TimelineDragMode::trim_right &&
                           drag_clip_id_ == clip.id)) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                      }
                      if (ImGui::IsItemActivated()) {
                        selected_clip_ = static_cast<int>(i);
                        timeline_drag_mode_ = TimelineDragMode::trim_right;
                        drag_clip_id_ = clip.id;
                        drag_initial_out_ = clip.source_out;
                        drag_start_mouse_x_ = ImGui::GetMousePos().x;
                        push_undo_state();
                      }

                      // Active Trim / Reorder drag updates
                      if (timeline_drag_mode_ != TimelineDragMode::none &&
                          drag_clip_id_ == clip.id) {
                        if (ImGui::IsMouseDown(0)) {
                          const float dx_px =
                              ImGui::GetMousePos().x - drag_start_mouse_x_;
                          const auto dt_us =
                              static_cast<Timestamp::rep>(std::llround(
                                  static_cast<double>(dx_px / px_per_sec) *
                                  clip.speed * 1'000'000.0));
                          constexpr Timestamp::rep kMinClipUs =
                              100'000; // 0.1s minimum

                          if (timeline_drag_mode_ ==
                              TimelineDragMode::trim_left) {
                            const Timestamp cand_in{std::clamp<Timestamp::rep>(
                                drag_initial_in_.count() + dt_us, 0,
                                clip.source_out.count() - kMinClipUs)};
                            sequence_.trim(clip.id, cand_in, clip.source_out);
                            sync_sequence_transport();
                          } else if (timeline_drag_mode_ ==
                                     TimelineDragMode::trim_right) {
                            Timestamp cand_out{std::clamp<Timestamp::rep>(
                                drag_initial_out_.count() + dt_us,
                                clip.source_in.count() + kMinClipUs,
                                clip.take_duration.count())};
                            if (timeline_snap_ &&
                                std::abs(ImGui::GetMousePos().x - playhead_x) <=
                                    8.0F) {
                              const Timestamp snapped =
                                  clip.source_in +
                                  Timestamp{
                                      static_cast<Timestamp::rep>(std::llround(
                                          static_cast<double>(
                                              (sequence_transport_.playhead() -
                                               start_us)
                                                  .count()) *
                                          clip.speed))};
                              if (snapped >
                                      clip.source_in + Timestamp{kMinClipUs} &&
                                  snapped <= clip.take_duration) {
                                cand_out = snapped;
                              }
                            }
                            sequence_.trim(clip.id, clip.source_in, cand_out);
                            sync_sequence_transport();
                          } else if (timeline_drag_mode_ ==
                                     TimelineDragMode::reorder) {
                            const float mx = ImGui::GetMousePos().x - origin.x;
                            drag_target_index_ = ends_copy.size() - 1;
                            float ind_x =
                                origin.x +
                                (static_cast<float>(ends_copy.back().count()) /
                                 1'000'000.0F) *
                                    px_per_sec;
                            for (std::size_t j = 0; j < ends_copy.size(); ++j) {
                              const float sx =
                                  (j == 0) ? 0.0F
                                           : (static_cast<float>(
                                                  ends_copy[j - 1].count()) /
                                              1'000'000.0F * px_per_sec);
                              const float ex =
                                  (static_cast<float>(ends_copy[j].count()) /
                                   1'000'000.0F) *
                                  px_per_sec;
                              if (mx < (sx + ex) * 0.5F) {
                                drag_target_index_ = j;
                                ind_x = origin.x + sx;
                                break;
                              }
                            }
                            if (drag_target_index_ != i) {
                              dl->AddLine(ImVec2(ind_x, v1_p0.y),
                                          ImVec2(ind_x, a1_p1.y),
                                          IM_COL32(255, 220, 90, 255), 3.0F);
                            }
                          }
                        } else {
                          if (timeline_drag_mode_ ==
                                  TimelineDragMode::reorder &&
                              drag_target_index_ != i) {
                            push_undo_state();
                            sequence_.move(clip.id, drag_target_index_);
                            selected_clip_ =
                                static_cast<int>(drag_target_index_);
                            sync_sequence_transport();
                          }
                          timeline_drag_mode_ = TimelineDragMode::none;
                          drag_clip_id_.clear();
                        }
                      }

                      ImGui::PopID();
                    }

                    // Full-height Red Playhead Needle
                    dl->AddLine(ImVec2(playhead_x, ruler_p0.y),
                                ImVec2(playhead_x, a1_p1.y),
                                IM_COL32(250, 75, 75, 255), 2.0F);
                    dl->AddTriangleFilled(ImVec2(playhead_x - 6.0F, ruler_p0.y),
                                          ImVec2(playhead_x + 6.0F, ruler_p0.y),
                                          ImVec2(playhead_x, ruler_p0.y + 9.0F),
                                          IM_COL32(250, 75, 75, 255));
    }
    ImGui::EndChild();
    ImGui::EndTable();
  }

  void DirectorUI::render_edit_tab() {
    const float avail_h = ImGui::GetContentRegionAvail().y;
    const float inspector_h =
        (selected_clip_ >= 0 &&
         selected_clip_ < static_cast<int>(sequence_.clips().size()))
            ? 92.0F
            : 58.0F;
    const float ratio = (monitor_size_preset_ == 0)
                            ? 0.50F
                            : ((monitor_size_preset_ == 2) ? 0.72F : 0.62F);
    const float body_h = std::max(300.0F, avail_h - inspector_h);
    const float top_h =
        std::clamp(body_h * ratio, 180.0F, std::max(180.0F, body_h - 135.0F));
    const float timeline_h = std::max(130.0F, body_h - top_h - 10.0F);

    if (popout_monitor_) {
      render_media_bin(top_h);
    } else if (ImGui::BeginTable("NleTopSplit", 2,
                                 ImGuiTableFlags_Resizable |
                                     ImGuiTableFlags_BordersInnerV)) {
      ImGui::TableSetupColumn("Bin", ImGuiTableColumnFlags_WidthStretch, 0.28F);
      ImGui::TableSetupColumn("Monitor", ImGuiTableColumnFlags_WidthStretch,
                              0.72F);
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      render_media_bin(top_h);
      ImGui::TableSetColumnIndex(1);
      render_video_monitor_pane(top_h, true);
      ImGui::EndTable();
    }

    ImGui::Separator();
    render_clip_inspector();
    ImGui::Separator();
    render_visual_timeline(timeline_h);
  }

  bool DirectorUI::start_sequence_export(std::string * out_message) {
    if (sequence_.clips().empty()) {
      std::string msg =
          "Timeline sequence is empty; add at least one clip before exporting.";
      status_banner_ = msg;
      if (out_message) {
        *out_message = std::move(msg);
      }
      return false;
    }
    settings_.export_config.output_folder = export_folder_buf_;
    settings_.export_config.title_text = title_overlay_buf_;
    const std::filesystem::path out_dir = resolved_export_dir();
    const std::string base_name = (std::strlen(export_filename_buf_) > 0)
                                      ? std::string{export_filename_buf_}
                                      : std::string{"SkyrimCinemaExport.mp4"};
    const std::filesystem::path raw_out_path =
        (settings_.export_config.format == ExportFormat::png_sequence)
            ? (out_dir / utf8_to_path(base_name).stem())
            : (out_dir / utf8_to_path(base_name));
    const std::filesystem::path out_path =
        resolve_unique_export_path(raw_out_path, overwrite_existing_export_);

    std::unordered_map<std::string, ExportCameraSource> cam_map;
    for (const auto &clip : sequence_.clips()) {
      const std::string key = clip.take_id + "|" + clip.camera_id;
      if (cam_map.find(key) == cam_map.end()) {
        cam_map.emplace(key,
                        resolve_camera_source(clip.take_id, clip.camera_id));
      }
    }

    if (!video_exporter_.start_export(sequence_, build_take_mp4_map(),
                                      std::move(cam_map),
                                      settings_.export_config, out_path)) {
      std::string msg = video_exporter_.progress().message;
      if (msg.empty()) {
        msg = "Export is already running.";
      }
      status_banner_ = msg;
      if (out_message) {
        *out_message = std::move(msg);
      }
      return false;
    }
    std::string msg =
        "Rendering sequence to '" + path_to_utf8(out_path) + "'...";
    status_banner_ = msg;
    if (out_message) {
      *out_message = std::move(msg);
    }
    return true;
  }

  // -------------------------------------------------------------------------
  // Tab 3: Export
  // -------------------------------------------------------------------------

  void DirectorUI::render_export_tab() {
    int format_idx =
        settings_.export_config.format == ExportFormat::png_sequence ? 1 : 0;
    const char *formats[]{"MP4 (H.264 Video via Media Foundation)",
                          "PNG Image Sequence (Lossless)"};
    if (ImGui::Combo("Output Format", &format_idx, formats, 2)) {
      settings_.export_config.format = (format_idx == 1)
                                           ? ExportFormat::png_sequence
                                           : ExportFormat::mp4_h264_mf;
    }

    int preset_idx = 1;
    if (settings_.export_config.preset == QualityPreset::fast_preview) {
      preset_idx = 0;
    } else if (settings_.export_config.preset == QualityPreset::high_quality) {
      preset_idx = 2;
    }
    const char *presets[]{"Fast Preview (8 Mbps)", "Balanced (16 Mbps)",
                          "High Quality (30 Mbps)"};
    if (ImGui::Combo("Encoding Preset", &preset_idx, presets, 3)) {
      if (preset_idx == 0) {
        settings_.export_config.preset = QualityPreset::fast_preview;
      } else if (preset_idx == 2) {
        settings_.export_config.preset = QualityPreset::high_quality;
      } else {
        settings_.export_config.preset = QualityPreset::balanced;
      }
    }

    struct ResolutionChoice {
      const char *label;
      int w;
      int h;
    };
    constexpr ResolutionChoice kResolutions[]{
        {"1280 x 720 (720p - Fast / Legacy)", 1280, 720},
        {"1920 x 1080 (1080p - Balanced)", 1920, 1080},
        {"1920 x 1200 (16:10 Native)", 1920, 1200},
        {"2560 x 1440 (1440p)", 2560, 1440},
        {"3840 x 2160 (4K UHD)", 3840, 2160}};
    constexpr int kResCount = 5;
    int res_idx = 1;
    for (int idx = 0; idx < kResCount; ++idx) {
      if (settings_.export_config.width == kResolutions[idx].w &&
          settings_.export_config.height == kResolutions[idx].h) {
        res_idx = idx;
        break;
      }
    }
    if (ImGui::BeginCombo("Resolution", kResolutions[res_idx].label)) {
      for (int idx = 0; idx < kResCount; ++idx) {
        const bool selected = (idx == res_idx);
        if (ImGui::Selectable(kResolutions[idx].label, selected)) {
          settings_.export_config.width = kResolutions[idx].w;
          settings_.export_config.height = kResolutions[idx].h;
        }
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }

    int fps_idx = (settings_.export_config.fps == 24)
                      ? 0
                      : ((settings_.export_config.fps == 60) ? 2 : 1);
    const char *fps_labels[]{"24 fps (Cinema)", "30 fps", "60 fps"};
    if (ImGui::Combo("Frame Rate", &fps_idx, fps_labels, 3)) {
      settings_.export_config.fps =
          (fps_idx == 0) ? 24 : ((fps_idx == 2) ? 60 : 30);
    }

    ImGui::Checkbox("Include Game Audio (AAC 48 kHz)",
                    &settings_.export_config.include_game_audio);
    ImGui::SameLine();
    ImGui::Checkbox("Overwrite existing file", &overwrite_existing_export_);

    ImGui::Separator();
    ImGui::TextUnformatted("Quick Finishing (Master Fades & Lower-Third Title)");
    ImGui::SetNextItemWidth(160.0F);
    ImGui::SliderFloat("Master Fade In", &settings_.export_config.master_fade_in_sec,
                       0.0F, 3.0F, "%.2fs");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0F);
    ImGui::SliderFloat("Master Fade Out", &settings_.export_config.master_fade_out_sec,
                       0.0F, 3.0F, "%.2fs");

    ImGui::SetNextItemWidth(260.0F);
    if (ImGui::InputTextWithHint("Title / Lower-Third",
                                 "Optional scene title overlay...",
                                 title_overlay_buf_, sizeof(title_overlay_buf_))) {
      settings_.export_config.title_text = title_overlay_buf_;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(95.0F);
    ImGui::SliderFloat("Dur", &settings_.export_config.title_duration_sec,
                       0.5F, 15.0F, "%.1fs");
    ImGui::SameLine();
    const char *pos_labels[]{"Bottom-Left", "Bottom-Center", "Top-Center"};
    ImGui::SetNextItemWidth(130.0F);
    ImGui::Combo("Position", &settings_.export_config.title_position,
                 pos_labels, 3);

    ImGui::Separator();
    ImGui::InputText("Output Filename", export_filename_buf_,
                     sizeof(export_filename_buf_));
    ImGui::InputText("Output Folder", export_folder_buf_,
                     sizeof(export_folder_buf_));
    ImGui::InputText("Project / EDL File (.scproj.json)", project_path_buf_,
                     sizeof(project_path_buf_));

    if (ImGui::Button("Save Export Settings")) {
      settings_.export_config.output_folder = export_folder_buf_;
      settings_.export_config.title_text = title_overlay_buf_;
      save_settings_safe("Saved export configuration to SkyrimCinema.ini.");
    }
    ImGui::SameLine();
    if (ImGui::Button("Export Sequence Project / EDL (.scproj.json)")) {
      save_project_file();
    }

    ImGui::Separator();
    const double seq_sec =
        static_cast<double>(sequence_.duration().count()) / 1'000'000.0;
    const double mbps =
        (settings_.export_config.preset == QualityPreset::fast_preview)
            ? 8.0
            : ((settings_.export_config.preset == QualityPreset::high_quality)
                   ? 30.0
                   : 16.0);
    const auto est_bytes =
        static_cast<std::uint64_t>((mbps * 125'000.0) * seq_sec);
    ImGui::Text(
        "Sequence: %zu clip(s), %s  |  Estimated H.264 Output: %s  |  Disk "
        "Free: %s",
        sequence_.clips().size(), format_timecode(sequence_.duration()).c_str(),
        format_bytes_human(est_bytes).c_str(),
        storage_status_.disk_query_ok
            ? format_bytes_human(storage_status_.free_disk_bytes).c_str()
            : "N/A");

    const ExportProgress prog = video_exporter_.progress();
    if (last_export_was_running_ && !prog.running) {
      scan_exports_directory();
    }
    last_export_was_running_ = prog.running;

    ImGui::BeginDisabled(sequence_.clips().empty() || prog.running);
    if (ImGui::Button("Render Final MP4 / PNG Video")) {
      (void)start_sequence_export();
    }
    ImGui::EndDisabled();
    if (prog.running) {
      ImGui::SameLine();
      if (ImGui::Button("Cancel Export")) {
        video_exporter_.cancel();
      }
      const float frac =
          (prog.total_frames > 0)
              ? static_cast<float>(static_cast<double>(prog.current_frame) /
                                   static_cast<double>(prog.total_frames))
              : 0.0F;
      ImGui::ProgressBar(frac, ImVec2(-1.0F, 18.0F));
      ImGui::Text("%s", prog.message.c_str());
    } else if (prog.finished) {
      const ImVec4 col = prog.succeeded ? ImVec4(0.40F, 0.90F, 0.50F, 1.0F)
                                        : ImVec4(0.98F, 0.40F, 0.40F, 1.0F);
      ImGui::TextColored(col, "%s (%s)", prog.message.c_str(),
                         path_to_utf8(prog.output_path).c_str());
    }

    ImGui::Separator();
    ImGui::Text("Rendered Exports (%zu):", exports_.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh##Exports")) {
      scan_exports_directory();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Open Exports Folder")) {
      open_exports_folder();
    }

    if (!pending_delete_export_name_.empty()) {
      int exp_del_idx = -1;
      for (int ei = 0; ei < static_cast<int>(exports_.size()); ++ei) {
        if (exports_[static_cast<std::size_t>(ei)].name ==
            pending_delete_export_name_) {
          exp_del_idx = ei;
          break;
        }
      }
      if (exp_del_idx < 0) {
        pending_delete_export_name_.clear();
      } else {
        ImGui::PushStyleColor(ImGuiCol_ChildBg,
                              ImVec4(0.28F, 0.10F, 0.10F, 0.90F));
        if (ImGui::BeginChild("ConfirmDeleteExportBox", ImVec2(0.0F, 48.0F),
                              true)) {
          ImGui::TextColored(ImVec4(1.0F, 0.72F, 0.72F, 1.0F),
                             "Delete export '%s' from disk?",
                             pending_delete_export_name_.c_str());
          ImGui::SameLine();
          if (ImGui::SmallButton("Confirm Delete##Exp")) {
            delete_export_entry(exp_del_idx);
          }
          ImGui::SameLine();
          if (ImGui::SmallButton("Cancel##Exp")) {
            pending_delete_export_name_.clear();
          }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
      }
    }

    if (ImGui::BeginTable("ExportsTable", 5,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_ScrollY,
                          ImVec2(0.0F, 145.0F))) {
      ImGui::TableSetupColumn("Filename");
      ImGui::TableSetupColumn("Format / Res", ImGuiTableColumnFlags_WidthFixed,
                              155.0F);
      ImGui::TableSetupColumn("Dur", ImGuiTableColumnFlags_WidthFixed, 76.0F);
      ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 84.0F);
      ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed,
                              96.0F);
      ImGui::TableHeadersRow();
      for (int ei = 0; ei < static_cast<int>(exports_.size()); ++ei) {
        const auto &rec = exports_[static_cast<std::size_t>(ei)];
        ImGui::PushID(ei + 4000);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(rec.name.c_str());
        ImGui::TableSetColumnIndex(1);
        if (rec.is_png_sequence) {
          ImGui::TextUnformatted("PNG Sequence");
        } else {
          ImGui::Text("MP4 %dx%d%s", rec.width, rec.height,
                      rec.has_audio ? "+AAC" : "");
        }
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(
            format_timecode(Timestamp{static_cast<std::int64_t>(
                                std::llround(rec.duration_seconds * 1'000'000.0))})
                .c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::TextUnformatted(format_bytes_human(rec.byte_size).c_str());
        ImGui::TableSetColumnIndex(4);
        if (ImGui::SmallButton("Play")) {
          ShellExecuteW(nullptr, L"open", rec.path.c_str(), nullptr, nullptr,
                        SW_SHOWNORMAL);
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.48F, 0.16F, 0.16F, 0.90F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(0.78F, 0.22F, 0.22F, 1.0F));
        if (ImGui::SmallButton("Del")) {
          pending_delete_export_name_ = rec.name;
        }
        ImGui::PopStyleColor(2);
        ImGui::PopID();
      }
      ImGui::EndTable();
    }
  }

  // -------------------------------------------------------------------------
  // Tab 4: Settings — Key Conflict Studio & System
  // -------------------------------------------------------------------------

  void DirectorUI::render_settings_tab() {
    if (slot_conflict_reports_.size() != 4) {
      refresh_conflict_cache();
    }

    ImGui::TextUnformatted(
        "Scope A - Global Hotkeys & Live Skyrim ControlMap Conflict Studio");
    if (ImGui::Button("Apply Function-Key Safe Preset (Recommended)")) {
      apply_hotkey_preset(settings_, HotkeyPreset::function_keys);
      conflict_prompt_.active = false;
      save_settings_safe(
          "Applied Function-Key Safe Preset (Shift+F8/F6/F7/F10).");
    }
    ImGui::SameLine();
    if (ImGui::Button("Apply Numpad Filmmaker Preset")) {
      apply_hotkey_preset(settings_, HotkeyPreset::numpad);
      conflict_prompt_.active = false;
      save_settings_safe("Applied Numpad Preset (Shift+F8, NumPad7/8/9).");
    }
    ImGui::SameLine();
    if (ImGui::Button("Rescan Skyrim ControlMap")) {
      if (rescan_controlmap_fn_) {
        set_game_key_bindings(rescan_controlmap_fn_());
        status_banner_ = "Rescanned live Skyrim ControlMap (" +
                         std::to_string(game_key_bindings_.size()) +
                         " key bindings).";
      } else {
        refresh_conflict_cache();
      }
    }

    if (rebind_target_ != RebindTarget::none) {
      ImGui::TextColored(ImVec4(0.95F, 0.80F, 0.30F, 1.0F),
                         "Press any key or chord for '%s' (Esc to cancel)...",
                         hotkey_slot_label(slot_for_target(rebind_target_)));
    }

    if (conflict_prompt_.active) {
      ImGui::PushStyleColor(ImGuiCol_ChildBg,
                            ImVec4(0.22F, 0.10F, 0.10F, 0.90F));
      if (ImGui::BeginChild("ConflictResolutionBox", ImVec2(0.0F, 108.0F),
                            true)) {
        ImGui::TextColored(
            ImVec4(1.0F, 0.40F, 0.40F, 1.0F),
            "CONFLICT RESOLUTION: %s -> '%s' [%s]",
            hotkey_slot_label(conflict_prompt_.slot),
            format_hotkey(conflict_prompt_.candidate).c_str(),
            conflict_severity_label(conflict_prompt_.report.worst));
        for (const auto &f : conflict_prompt_.report.findings) {
          ImGui::Text("  [%s] %s", f.source.c_str(), f.detail.c_str());
        }

        if (conflict_prompt_.report.has_internal_duplicate) {
          if (ImGui::Button("Swap Keys")) {
            HotkeyBinding *a = hotkey_for_slot(conflict_prompt_.slot);
            HotkeyBinding *b =
                hotkey_for_slot(conflict_prompt_.report.duplicate_slot);
            const HotkeyBinding prev = *a;
            *a = *b;
            *b = prev;
            conflict_prompt_.active = false;
            save_settings_safe("Swapped conflicting internal hotkeys.");
          }
          ImGui::SameLine();
          if (ImGui::Button("Overwrite (Disable Prior)")) {
            *hotkey_for_slot(conflict_prompt_.slot) =
                conflict_prompt_.candidate;
            hotkey_for_slot(conflict_prompt_.report.duplicate_slot)->enabled =
                false;
            conflict_prompt_.active = false;
            save_settings_safe("Assigned hotkey and disabled prior duplicate.");
          }
        } else {
          const std::string sug = "Use Clean Suggestion (" +
                                  format_hotkey(conflict_prompt_.suggested) +
                                  ")";
          if (ImGui::Button(sug.c_str())) {
            *hotkey_for_slot(conflict_prompt_.slot) =
                conflict_prompt_.suggested;
            conflict_prompt_.active = false;
            save_settings_safe("Applied conflict-free hotkey suggestion.");
          }
          if (conflict_prompt_.report.worst != ConflictSeverity::forbidden) {
            ImGui::SameLine();
            if (ImGui::Button("Bind Anyway (Override Warning)")) {
              *hotkey_for_slot(conflict_prompt_.slot) =
                  conflict_prompt_.candidate;
              conflict_prompt_.active = false;
              save_settings_safe(
                  "Saved hotkey with conflict warning acknowledged.");
            }
          }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
          conflict_prompt_.active = false;
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleColor();
    }

    struct SlotRow {
      HotkeySlot slot;
      RebindTarget target;
      HotkeyBinding default_val;
    };
    const std::array<SlotRow, 4> rows = {{
        {HotkeySlot::toggle, RebindTarget::toggle,
         HotkeyBinding{VK_F8, true, false, false, true}},
        {HotkeySlot::rec_start, RebindTarget::rec_start,
         HotkeyBinding{VK_F6, true, false, false, true}},
        {HotkeySlot::rec_pause, RebindTarget::rec_pause,
         HotkeyBinding{VK_F7, true, false, false, true}},
        {HotkeySlot::rec_stop, RebindTarget::rec_stop,
         HotkeyBinding{VK_F10, true, false, false, true}},
    }};

    if (ImGui::BeginTable("HotkeyConflictTable", 5,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
      ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed,
                              130.0F);
      ImGui::TableSetupColumn("Binding", ImGuiTableColumnFlags_WidthFixed,
                              105.0F);
      ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed,
                              78.0F);
      ImGui::TableSetupColumn("Conflict Analysis",
                              ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthFixed,
                              230.0F);
      ImGui::TableHeadersRow();

      for (std::size_t idx = 0; idx < rows.size(); ++idx) {
        const auto &r = rows[idx];
        const auto &rep = slot_conflict_reports_[idx];
        HotkeyBinding *ptr = hotkey_for_slot(r.slot);

        ImGui::PushID(static_cast<int>(idx));
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(hotkey_slot_label(r.slot));
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(format_hotkey(*ptr).c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextColored(severity_color(rep.worst), "%s",
                           conflict_severity_label(rep.worst));
        ImGui::TableSetColumnIndex(3);
        if (!rep.findings.empty()) {
          ImGui::TextWrapped("%s: %s", rep.findings.front().source.c_str(),
                             rep.findings.front().detail.c_str());
        }
        ImGui::TableSetColumnIndex(4);
        if (ImGui::SmallButton("Rebind")) {
          rebind_target_ = r.target;
          conflict_prompt_.active = false;
        }
        if (rep.worst != ConflictSeverity::clean) {
          ImGui::SameLine();
          if (ImGui::SmallButton("Auto-Fix")) {
            *ptr = suggest_clean_hotkey(r.slot, settings_, game_key_bindings_);
            save_settings_safe("Auto-fixed hotkey to conflict-free binding.");
          }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Default")) {
          *ptr = r.default_val;
          save_settings_safe("Reset hotkey to safe default.");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Off")) {
          ptr->enabled = false;
          save_settings_safe("Disabled hotkey.");
        }
        ImGui::PopID();
      }
      ImGui::EndTable();
    }

    if (ImGui::CollapsingHeader(
            "Scope B - In-Panel NLE Shortcuts (Zero Gameplay Conflict)")) {
      const auto shortcuts = panel_nle_shortcuts();
      if (ImGui::BeginTable("NleShortcutsTable", 3,
                            ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthFixed,
                                120.0F);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed,
                                90.0F);
        ImGui::TableSetupColumn("Function", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto &s : shortcuts) {
          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          ImGui::TextUnformatted(s.keys);
          ImGui::TableSetColumnIndex(1);
          ImGui::TextUnformatted(s.category);
          ImGui::TableSetColumnIndex(2);
          ImGui::TextUnformatted(s.action);
        }
        ImGui::EndTable();
      }
    }

    ImGui::Separator();
    ImGui::TextUnformatted("Storage Budget & Appearance:");
    float max_gb = static_cast<float>(settings_.storage_config.max_storage_gb);
    if (ImGui::SliderFloat("Max Take Storage (GB)", &max_gb, 0.25F, 250.0F,
                           "%.2f GB")) {
      settings_.storage_config.max_storage_gb = static_cast<double>(max_gb);
      refresh_storage_status();
    }
    float min_free_gb =
        static_cast<float>(settings_.storage_config.min_free_disk_gb);
    if (ImGui::SliderFloat("Min Free Disk Reserve (GB)", &min_free_gb, 0.10F,
                           50.0F, "%.2f GB")) {
      settings_.storage_config.min_free_disk_gb =
          static_cast<double>(min_free_gb);
      refresh_storage_status();
    }
    ImGui::InputText("Takes Folder", takes_folder_buf_,
                     sizeof(takes_folder_buf_));
    ImGui::SliderFloat("Panel Opacity", &settings_.panel_opacity, 0.40F, 1.00F,
                       "%.2f");
    if (ImGui::Checkbox("Trace Logging (SkyrimCinema.log)",
                        &settings_.trace_logging)) {
      if (auto logger = spdlog::default_logger()) {
        const auto level = settings_.trace_logging ? spdlog::level::trace
                                                   : spdlog::level::info;
        logger->set_level(level);
        logger->flush_on(level);
      }
    }
    if (ImGui::Button("Save All Settings")) {
      settings_.export_config.output_folder = export_folder_buf_;
      settings_.storage_config.takes_folder = takes_folder_buf_;
      save_settings_safe("Saved Director settings to SkyrimCinema.ini.");
      scan_takes_directory();
      refresh_storage_status();
    }
  }

  // -------------------------------------------------------------------------
  // ISccCommandTarget implementation (28 non-destructive `scc*` commands)
  // -------------------------------------------------------------------------

  SccResult DirectorUI::scc_status() {
    refresh_storage_status();
    refresh_conflict_cache();
    const std::string prof =
        profiles_.empty()
            ? "none"
            : profiles_[static_cast<std::size_t>(selected_profile_)].name;
    const std::string rig =
        (!profiles_.empty() && selected_rig_ >= 0 &&
         selected_rig_ <
             static_cast<int>(
                 profiles_[static_cast<std::size_t>(selected_profile_)]
                     .rigs.size()))
            ? profiles_[static_cast<std::size_t>(selected_profile_)]
                  .rigs[static_cast<std::size_t>(selected_rig_)]
                  .id
            : "none";

    const char *rec_state = "IDLE";
    if (capture_clock_.state() == CaptureState::recording) {
      rec_state = recording_paused_ ? "PAUSED" : "RECORDING";
    }

    std::vector<std::string> lines;
    lines.push_back(
        std::string{"[scc] Panel: "} + (panel_open_ref_ ? "OPEN" : "CLOSED") +
        " | Hotkeys: toggle=" + format_hotkey(settings_.toggle_hotkey) +
        ", rec=" + format_hotkey(settings_.rec_start_hotkey) +
        ", pause=" + format_hotkey(settings_.rec_pause_hotkey) +
        ", stop=" + format_hotkey(settings_.rec_stop_hotkey));
    lines.push_back(std::string{"[scc] Capture: "} + rec_state +
                    (active_take_id_.empty()
                         ? ""
                         : (" (" + active_take_id_ + " @ " +
                            format_timecode(capture_clock_.elapsed()) + ")")) +
                    " | Profile: " + prof + " | Rig: " + rig);
    lines.push_back(
        std::string{"[scc] Storage ["} +
        storage_health_label(storage_status_.health) +
        "]: " + format_bytes_human(storage_status_.used_by_takes_bytes) +
        " / " + format_bytes_human(storage_status_.cap_bytes) + " (" +
        std::to_string(storage_status_.take_count) + " takes), Avail: " +
        format_bytes_human(storage_status_.remaining_budget_bytes));
    lines.push_back("[scc] NLE: " + std::to_string(sequence_.clips().size()) +
                    " cut(s), seq=" + format_timecode(sequence_.duration()) +
                    ", trace=" + (settings_.trace_logging ? "on" : "off"));
    return make_scc_result(true, std::move(lines));
  }

  SccResult DirectorUI::scc_set_panel_open(bool open) {
    requested_panel_open_ = open;
    panel_open_request_pending_ = true;
    panel_open_ref_ = open;
    return make_scc_result(true, {std::string{"[scc] Director panel "} +
                                  (open ? "opened." : "closed.")});
  }

  SccResult DirectorUI::scc_set_hotkey(std::string_view which,
                                       std::string_view combo) {
    const std::string target = to_lower_copy(which);
    HotkeySlot slot = HotkeySlot::toggle;
    if (target == "toggle") {
      slot = HotkeySlot::toggle;
    } else if (target == "recstart" || target == "start") {
      slot = HotkeySlot::rec_start;
    } else if (target == "recstop" || target == "stop") {
      slot = HotkeySlot::rec_stop;
    } else if (target == "recpause" || target == "pause") {
      slot = HotkeySlot::rec_pause;
    } else {
      return make_scc_result(false, {"[scc] Unknown hotkey slot. Valid: "
                                     "toggle, recstart, recstop, recpause."});
    }

    const HotkeyBinding parsed = parse_hotkey(combo);
    if (!parsed.enabled || !is_supported_hotkey_vk(parsed.vk_code)) {
      return make_scc_result(false,
                             {"[scc] Could not parse supported hotkey combo '" +
                              std::string{combo} + "'."});
    }

    const ConflictReport rep =
        analyze_hotkey_conflict(slot, parsed, settings_, game_key_bindings_);
    if (rep.worst == ConflictSeverity::forbidden) {
      std::vector<std::string> lines;
      lines.push_back("[scc] Blocked conflicting hotkey '" +
                      format_hotkey(parsed) + "':");
      for (const auto &f : rep.findings) {
        lines.push_back("  [" + f.source + "] " + f.detail);
      }
      const auto sug =
          suggest_clean_hotkey(slot, settings_, game_key_bindings_);
      lines.push_back("  Suggested clean key: " + format_hotkey(sug));
      return make_scc_result(false, std::move(lines));
    }

    *hotkey_for_slot(slot) = parsed;
    save_settings_safe("Updated hotkey via console command.");
    std::vector<std::string> lines;
    lines.push_back("[scc] Set " + target + " hotkey to " +
                    format_hotkey(parsed) + " [" +
                    conflict_severity_label(rep.worst) + "].");
    if (rep.worst != ConflictSeverity::clean && !rep.findings.empty()) {
      lines.push_back("  Warning: [" + rep.findings.front().source + "] " +
                      rep.findings.front().detail);
    }
    return make_scc_result(true, std::move(lines));
  }

  SccResult DirectorUI::scc_preflight(bool acknowledge) {
    if (acknowledge) {
      preflight_conditions_.limitations_acknowledged = true;
    }
    refresh_storage_status();
    if (profiles_.empty()) {
      return make_scc_result(false, {"[scc] No camera profiles loaded."});
    }
    const auto &current =
        profiles_[static_cast<std::size_t>(selected_profile_)];
    const auto report = run_preflight(current, preflight_conditions_);
    std::vector<std::string> lines;
    lines.push_back(std::string{"[scc] Preflight ("} + current.name +
                    "): " + (report.ready() ? "READY" : "BLOCKED"));
    for (const auto &err : report.errors) {
      lines.push_back("  [BLOCKED] " + err);
    }
    for (const auto &warn : report.warnings) {
      lines.push_back("  [WARN] " + warn);
    }
    return make_scc_result(report.ready(), std::move(lines));
  }

  SccResult DirectorUI::scc_rec_start(std::string_view mode,
                                      std::string_view label) {
    if (mode == "rolling") {
      recording_mode_ = RecordingMode::rolling;
    } else if (mode == "timed") {
      recording_mode_ = RecordingMode::timed;
    }
    std::string msg;
    const bool ok = start_recording(label, &msg);
    return make_scc_result(ok, {"[scc] " + msg});
  }

  SccResult DirectorUI::scc_rec_stop() {
    std::string msg;
    const bool ok = stop_recording(false, &msg);
    return make_scc_result(ok, {"[scc] " + msg});
  }

  SccResult DirectorUI::scc_rec_toggle_pause() {
    std::string msg;
    const bool ok = toggle_recording_pause(&msg);
    return make_scc_result(ok, {"[scc] " + msg});
  }

  SccResult DirectorUI::scc_storage(std::string_view subcmd, double value_gb) {
    if (subcmd == "cap") {
      settings_.storage_config.max_storage_gb =
          std::clamp(value_gb, 0.25, 2000.0);
      save_settings_safe("Updated storage cap via console command.");
    } else if (subcmd == "reserve") {
      settings_.storage_config.min_free_disk_gb =
          std::clamp(value_gb, 0.10, 500.0);
      save_settings_safe("Updated disk reserve via console command.");
    } else if (subcmd != "status" && !subcmd.empty()) {
      return make_scc_result(
          false, {"[scc] Usage: sccstorage [cap <gb>] [reserve <gb>]"});
    }
    refresh_storage_status();
    return make_scc_result(
        true,
        {
            std::string{"[scc] Storage ["} +
                storage_health_label(storage_status_.health) + "] " +
                storage_status_.reason,
            "  Takes: " + std::to_string(storage_status_.take_count) + " (" +
                format_bytes_human(storage_status_.used_by_takes_bytes) +
                " / " + format_bytes_human(storage_status_.cap_bytes) +
                "), Free Disk: " +
                (storage_status_.disk_query_ok
                     ? format_bytes_human(storage_status_.free_disk_bytes)
                     : std::string{"N/A"}) +
                ", Reserve: " +
                format_bytes_human(storage_status_.reserve_bytes),
        });
  }

  SccResult DirectorUI::scc_list_takes() {
    scan_takes_directory();
    refresh_storage_status();
    if (takes_.empty()) {
      return make_scc_result(true, {"[scc] No recorded takes in " +
                                    path_to_utf8(resolved_takes_dir())});
    }
    std::vector<std::string> lines;
    lines.push_back("[scc] Recorded takes (" + std::to_string(takes_.size()) +
                    "):");
    for (const auto &t : takes_) {
      const auto dur = format_timecode(Timestamp{static_cast<std::int64_t>(
          std::llround(t.duration_seconds * 1'000'000.0))});
      lines.push_back("  " + t.id + " | " + dur + " | " +
                      format_bytes_human(t.byte_size) + " | " + t.status +
                      (t.label.empty() ? "" : (" | " + t.label)));
    }
    return make_scc_result(true, std::move(lines));
  }

  SccResult DirectorUI::scc_list_profiles() {
    std::vector<std::string> lines;
    lines.push_back("[scc] Camera profiles (" +
                    std::to_string(profiles_.size()) + "):");
    for (int idx = 0; idx < static_cast<int>(profiles_.size()); ++idx) {
      const auto &p = profiles_[static_cast<std::size_t>(idx)];
      lines.push_back(std::string{idx == selected_profile_ ? "* " : "  "} +
                      p.name + " (" + std::to_string(p.rigs.size()) + " rigs)");
    }
    return make_scc_result(true, std::move(lines));
  }

  SccResult DirectorUI::scc_select_profile(std::string_view name) {
    const std::string target = to_lower_copy(name);
    for (int idx = 0; idx < static_cast<int>(profiles_.size()); ++idx) {
      if (to_lower_copy(profiles_[static_cast<std::size_t>(idx)].name) ==
          target) {
        selected_profile_ = idx;
        selected_rig_ = 0;
        return make_scc_result(true,
                               {"[scc] Active profile: " +
                                profiles_[static_cast<std::size_t>(idx)].name});
      }
    }
    return make_scc_result(
        false, {"[scc] Profile not found: '" + std::string{name} + "'."});
  }

  SccResult DirectorUI::scc_select_rig(std::string_view id_or_index) {
    if (profiles_.empty()) {
      return make_scc_result(false, {"[scc] No profiles loaded."});
    }
    const auto &rigs =
        profiles_[static_cast<std::size_t>(selected_profile_)].rigs;
    if (rigs.empty()) {
      return make_scc_result(false, {"[scc] Active profile has no rigs."});
    }
    bool all_digits = !id_or_index.empty();
    int idx_1 = 0;
    for (const char ch : id_or_index) {
      if (ch < '0' || ch > '9') {
        all_digits = false;
        break;
      }
      idx_1 = idx_1 * 10 + (ch - '0');
    }
    if (all_digits && idx_1 >= 1 && idx_1 <= static_cast<int>(rigs.size())) {
      selected_rig_ = idx_1 - 1;
      return make_scc_result(
          true, {"[scc] Active rig: " +
                 rigs[static_cast<std::size_t>(selected_rig_)].id});
    }

    const std::string target = to_lower_copy(id_or_index);
    for (int idx = 0; idx < static_cast<int>(rigs.size()); ++idx) {
      if (to_lower_copy(rigs[static_cast<std::size_t>(idx)].id) == target) {
        selected_rig_ = idx;
        return make_scc_result(
            true, {"[scc] Active rig: " +
                   rigs[static_cast<std::size_t>(selected_rig_)].id});
      }
    }
    return make_scc_result(
        false, {"[scc] Rig not found: '" + std::string{id_or_index} + "'."});
  }

  SccResult DirectorUI::scc_set_fov(double fov_deg) {
    if (profiles_.empty()) {
      return make_scc_result(false, {"[scc] No profiles loaded."});
    }
    auto &rigs = profiles_[static_cast<std::size_t>(selected_profile_)].rigs;
    if (rigs.empty()) {
      return make_scc_result(false, {"[scc] Active profile has no rigs."});
    }
    const float clamped = static_cast<float>(std::clamp(fov_deg, 20.0, 120.0));
    auto &rig = rigs[static_cast<std::size_t>(selected_rig_)];
    rig.fov_degrees = clamped;
    return make_scc_result(
        true,
        {"[scc] Set rig '" + rig.id + "' FOV to " +
         std::to_string(static_cast<int>(std::lround(clamped))) + " deg."});
  }

  SccResult DirectorUI::scc_nle_play(double rate) {
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    if (rate == 0.0) {
      active.press_k();
      return make_scc_result(true, {"[scc] NLE paused."});
    }
    active.press_k();
    if (rate < 0.0) {
      const int taps =
          std::clamp(static_cast<int>(std::llround(std::abs(rate))), 1, 4);
      for (int t = 0; t < taps; ++t) {
        active.press_j(false);
      }
    } else {
      const int taps = std::clamp(static_cast<int>(std::llround(rate)), 1, 4);
      for (int t = 0; t < taps; ++t) {
        active.press_l(false);
      }
    }
    return make_scc_result(true,
                           {"[scc] NLE shuttle: " + active.status_label()});
  }

  SccResult DirectorUI::scc_nle_pause() {
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    active.press_k();
    return make_scc_result(true, {"[scc] NLE paused at " +
                                  format_timecode(active.playhead()) + "."});
  }

  SccResult DirectorUI::scc_nle_seek(double seconds) {
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    const double clamped = std::max(0.0, seconds);
    active.seek(Timestamp{
        static_cast<std::int64_t>(std::llround(clamped * 1'000'000.0))});
    return make_scc_result(true, {"[scc] NLE playhead at " +
                                  format_timecode(active.playhead()) + "."});
  }

  SccResult DirectorUI::scc_nle_step(int frames) {
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    active.step_frames(frames,
                       static_cast<double>(settings_.export_config.fps));
    return make_scc_result(true, {"[scc] NLE stepped to " +
                                  format_timecode(active.playhead()) + "."});
  }

  SccResult DirectorUI::scc_nle_mark(std::string_view action) {
    if (action == "in") {
      source_transport_.mark_in();
      return make_scc_result(
          true, {"[scc] Marked In: " +
                 format_timecode(source_transport_.mark_in_time())});
    }
    if (action == "out") {
      source_transport_.mark_out();
      return make_scc_result(
          true, {"[scc] Marked Out: " +
                 format_timecode(source_transport_.mark_out_time())});
    }
    if (action == "clear") {
      source_transport_.seek(Timestamp::zero());
      source_transport_.mark_in();
      source_transport_.seek(source_transport_.duration());
      source_transport_.mark_out();
      source_transport_.seek(Timestamp::zero());
      return make_scc_result(true,
                             {"[scc] Reset Mark In/Out to full source range."});
    }
    return make_scc_result(false, {"[scc] Usage: sccmark <in|out|clear>"});
  }

  SccResult DirectorUI::scc_nle_add_cut() {
    const std::size_t before = sequence_.clips().size();
    append_marked_cut();
    const bool ok = (sequence_.clips().size() > before);
    return make_scc_result(ok, {"[scc] " + status_banner_});
  }

  SccResult DirectorUI::scc_nle_undo() {
    if (undo_stack_.empty()) {
      return make_scc_result(false, {"[scc] Nothing to undo."});
    }
    undo_edit();
    return make_scc_result(true, {"[scc] " + status_banner_});
  }

  SccResult DirectorUI::scc_nle_redo() {
    if (redo_stack_.empty()) {
      return make_scc_result(false, {"[scc] Nothing to redo."});
    }
    redo_edit();
    return make_scc_result(true, {"[scc] " + status_banner_});
  }

  SccResult DirectorUI::scc_export_cfg(std::string_view key,
                                       std::string_view val) {
    const std::string v = to_lower_copy(val);
    if (key == "format") {
      if (v == "mp4") {
        settings_.export_config.format = ExportFormat::mp4_h264_mf;
      } else if (v == "png") {
        settings_.export_config.format = ExportFormat::png_sequence;
      } else {
        return make_scc_result(false, {"[scc] Format must be 'mp4' or 'png'."});
      }
    } else if (key == "preset") {
      if (v == "fast") {
        settings_.export_config.preset = QualityPreset::fast_preview;
      } else if (v == "balanced") {
        settings_.export_config.preset = QualityPreset::balanced;
      } else if (v == "high") {
        settings_.export_config.preset = QualityPreset::high_quality;
      } else {
        return make_scc_result(
            false, {"[scc] Preset must be 'fast', 'balanced', or 'high'."});
      }
    } else if (key == "res") {
      if (v == "720p") {
        settings_.export_config.width = 1280;
        settings_.export_config.height = 720;
      } else if (v == "1080p") {
        settings_.export_config.width = 1920;
        settings_.export_config.height = 1080;
      } else if (v == "1440p") {
        settings_.export_config.width = 2560;
        settings_.export_config.height = 1440;
      } else if (v == "4k") {
        settings_.export_config.width = 3840;
        settings_.export_config.height = 2160;
      } else {
        return make_scc_result(
            false, {"[scc] Resolution must be 720p, 1080p, 1440p, or 4k."});
      }
    } else if (key == "fps") {
      if (v == "24" || v == "30" || v == "60") {
        settings_.export_config.fps = std::stoi(v);
      } else {
        return make_scc_result(false, {"[scc] FPS must be 24, 30, or 60."});
      }
    } else if (key == "audio") {
      settings_.export_config.include_game_audio =
          (v == "on" || v == "1" || v == "true");
    } else {
      return make_scc_result(
          false,
          {"[scc] Usage: sccexportcfg <format|preset|res|fps|audio> <val>"});
    }
    save_settings_safe("Saved export config via console command.");
    return make_scc_result(
        true, {"[scc] Updated export config: " +
               std::to_string(settings_.export_config.width) + "x" +
               std::to_string(settings_.export_config.height) + " @ " +
               std::to_string(settings_.export_config.fps) + "fps"});
  }

  SccResult DirectorUI::scc_export_trigger() {
    const auto prog = video_exporter_.progress();
    if (prog.running) {
      return make_scc_result(
          true, {"[scc] Export running: " + std::to_string(prog.current_frame) +
                 " / " + std::to_string(prog.total_frames) + " (" +
                 prog.message + ")"});
    }
    std::string msg;
    const bool started = start_sequence_export(&msg);
    return make_scc_result(started, {"[scc] " + msg});
  }

  SccResult DirectorUI::scc_trace(std::string_view mode) {
    if (mode == "on") {
      settings_.trace_logging = true;
      save_settings_safe("Enabled trace logging.");
    } else if (mode == "off") {
      settings_.trace_logging = false;
      save_settings_safe("Disabled trace logging.");
    } else if (mode != "status" && !mode.empty()) {
      return make_scc_result(false, {"[scc] Usage: scctrace <on|off|status>"});
    }

    if (auto logger = spdlog::default_logger()) {
      const auto level =
          settings_.trace_logging ? spdlog::level::trace : spdlog::level::info;
      logger->set_level(level);
      logger->flush_on(level);
    }
    return make_scc_result(true, {std::string{"[scc] Trace logging is "} +
                                  (settings_.trace_logging ? "ON." : "OFF.")});
  }

  SccResult DirectorUI::scc_reload() {
    settings_ = load_director_settings(ini_path_);
    if (settings_.export_config.output_folder.empty()) {
      settings_.export_config.output_folder = path_to_utf8(default_export_dir_);
    }
    if (settings_.storage_config.takes_folder.empty()) {
      settings_.storage_config.takes_folder = path_to_utf8(default_takes_dir_);
    }
    sync_text_buffers_from_settings();
    if (rescan_controlmap_fn_) {
      game_key_bindings_ = rescan_controlmap_fn_();
    }
    refresh_conflict_cache();
    load_profiles();
    scan_takes_directory();
    refresh_storage_status();
    status_banner_ = "Reloaded INI settings, ControlMap, profiles, and takes.";
    return make_scc_result(
        true,
        {"[scc] Reloaded INI, ControlMap, " + std::to_string(profiles_.size()) +
         " profiles, and " + std::to_string(takes_.size()) + " takes."});
  }

  SccResult DirectorUI::scc_keys(std::string_view subcmd,
                                 std::string_view arg) {
    if (subcmd == "preset") {
      if (arg == "fkeys" || arg == "fn" || arg == "default") {
        apply_hotkey_preset(settings_, HotkeyPreset::function_keys);
        save_settings_safe("Applied Function-Key Safe Preset.");
        return make_scc_result(
            true, {"[scc] Applied Function-Key Safe Preset: Shift+F8 Panel, "
                   "Shift+F6 Rec, Shift+F7 Pause, Shift+F10 Stop."});
      }
      if (arg == "numpad" || arg == "np") {
        apply_hotkey_preset(settings_, HotkeyPreset::numpad);
        save_settings_safe("Applied Numpad Preset.");
        return make_scc_result(true,
                               {"[scc] Applied Numpad Preset: Shift+F8 Panel, "
                                "NumPad7 Rec, NumPad8 Pause, NumPad9 Stop."});
      }
      return make_scc_result(false,
                             {"[scc] Usage: scckeys preset <fkeys|numpad>"});
    }

    if (rescan_controlmap_fn_) {
      game_key_bindings_ = rescan_controlmap_fn_();
    }

    if (subcmd == "check") {
      try {
        const HotkeyBinding parsed = parse_hotkey(arg);
        const auto rep = analyze_hotkey_conflict(HotkeySlot::rec_start, parsed,
                                                 settings_, game_key_bindings_);
        std::vector<std::string> lines;
        lines.push_back("[scc] Conflict check for '" + format_hotkey(parsed) +
                        "': " + conflict_severity_label(rep.worst));
        for (const auto &f : rep.findings) {
          lines.push_back("  [" + f.source + "] " + f.detail);
        }
        return make_scc_result(true, std::move(lines));
      } catch (const std::exception &error) {
        return make_scc_result(false, {std::string{"[scc] "} + error.what()});
      }
    }

    refresh_conflict_cache();
    std::vector<std::string> lines;
    lines.push_back("[scc] Assigned Key Audit (" +
                    std::to_string(game_key_bindings_.size()) +
                    " live ControlMap bindings scanned):");
    constexpr std::array<HotkeySlot, 4> kSlots = {
        HotkeySlot::toggle, HotkeySlot::rec_start, HotkeySlot::rec_pause,
        HotkeySlot::rec_stop};
    for (std::size_t idx = 0; idx < kSlots.size(); ++idx) {
      const auto slot = kSlots[idx];
      const auto &rep = slot_conflict_reports_[idx];
      const std::string detail = rep.findings.empty()
                                     ? std::string{}
                                     : (" - " + rep.findings.front().detail);
      lines.push_back(std::string{"  "} + hotkey_slot_label(slot) + " = " +
                      format_hotkey(*hotkey_for_slot(slot)) + " [" +
                      conflict_severity_label(rep.worst) + "]" + detail);
    }
    return make_scc_result(true, std::move(lines));
  }
} // namespace skyrim_cinema
