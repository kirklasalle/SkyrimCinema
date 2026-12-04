#include "director_ui.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <limits>
#include <sstream>

namespace skyrim_cinema {
namespace {
constexpr std::uint64_t kEstimatedActiveBytesPerSec =
    65536ULL; // Staging telemetry rate

void ui_tooltip(const char *text) {
  if (text != nullptr && text[0] != '\0' &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort |
                           ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0F);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

void draw_framing_guides(ImDrawList *dl, const ImVec2 &p0, const ImVec2 &p1,
                         bool safe_guides, bool thirds, bool golden,
                         int golden_rotation = 0) {
  if (dl == nullptr) {
    return;
  }
  const float w = p1.x - p0.x;
  const float h = p1.y - p0.y;
  if (!(w > 4.0F) || !(h > 4.0F)) {
    return;
  }

  if (safe_guides) {
    const float ax = w * 0.05F;
    const float ay = h * 0.05F;
    dl->AddRect(ImVec2(p0.x + ax, p0.y + ay), ImVec2(p1.x - ax, p1.y - ay),
                IM_COL32(255, 255, 255, 55));
    const float tx = w * 0.10F;
    const float ty = h * 0.10F;
    dl->AddRect(ImVec2(p0.x + tx, p0.y + ty), ImVec2(p1.x - tx, p1.y - ty),
                IM_COL32(255, 255, 255, 32));
  }

  if (thirds) {
    const ImU32 tcol = IM_COL32(125, 210, 255, 115);
    const ImU32 tdot = IM_COL32(150, 225, 255, 175);
    for (const float f : {1.0F / 3.0F, 2.0F / 3.0F}) {
      dl->AddLine(ImVec2(p0.x + w * f, p0.y), ImVec2(p0.x + w * f, p1.y), tcol,
                  1.0F);
      dl->AddLine(ImVec2(p0.x, p0.y + h * f), ImVec2(p1.x, p0.y + h * f), tcol,
                  1.0F);
    }
    for (const float fx : {1.0F / 3.0F, 2.0F / 3.0F}) {
      for (const float fy : {1.0F / 3.0F, 2.0F / 3.0F}) {
        dl->AddCircleFilled(ImVec2(p0.x + w * fx, p0.y + h * fy), 2.5F, tdot);
      }
    }
  }

  if (golden) {
    constexpr float kInvPhi = 0.6180339887F;
    constexpr float kSmallPhi = 1.0F - kInvPhi; // ~0.381966
    const ImU32 gcol = IM_COL32(255, 208, 92, 125);
    const ImU32 gscol = IM_COL32(255, 218, 120, 165);
    for (const float f : {kSmallPhi, kInvPhi}) {
      dl->AddLine(ImVec2(p0.x + w * f, p0.y), ImVec2(p0.x + w * f, p1.y), gcol,
                  1.0F);
      dl->AddLine(ImVec2(p0.x, p0.y + h * f), ImVec2(p1.x, p0.y + h * f), gcol,
                  1.0F);
    }
    const int rot = ((golden_rotation % 4) + 4) % 4;
    auto map_golden_uv = [rot](float u, float v) noexcept -> ImVec2 {
      switch (rot) {
      case 1: // 90 deg CW -> Bottom-Right
        return ImVec2(1.0F - v, u);
      case 2: // 180 deg CW -> Bottom-Left
        return ImVec2(1.0F - u, 1.0F - v);
      case 3: // 270 deg CW -> Top-Left
        return ImVec2(v, 1.0F - u);
      case 0:
      default: // 0 deg -> Top-Right
        return ImVec2(u, v);
      }
    };
    // Delicate elliptical Golden Spiral inside [p0, p1] converging to the rotated focus eye
    constexpr float kPiF = 3.14159265F;
    constexpr int kSteps = 72;
    ImVec2 prev{};
    for (int i = 0; i <= kSteps; ++i) {
      const float t = static_cast<float>(i) / static_cast<float>(kSteps);
      const float ang = t * (2.5F * kPiF);
      const float decay = std::pow(kInvPhi, t * 5.0F);
      const float u = kInvPhi - kInvPhi * decay * std::cos(ang);
      const float v = kSmallPhi + kInvPhi * decay * std::sin(ang);
      const ImVec2 uv = map_golden_uv(u, v);
      const ImVec2 pt(p0.x + uv.x * w, p0.y + uv.y * h);
      if (i > 0) {
        dl->AddLine(prev, pt, gscol, 1.4F);
      }
      prev = pt;
    }
    const ImVec2 eye_uv = map_golden_uv(kInvPhi, kSmallPhi);
    dl->AddCircleFilled(ImVec2(p0.x + eye_uv.x * w, p0.y + eye_uv.y * h), 2.8F,
                        IM_COL32(255, 228, 130, 225));
  }
}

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
  if (id.rfind("take-", 0) != 0 || id.size() <= 5) {
    return false;
  }
  const char *begin = id.data() + 5;
  const char *end = id.data() + id.size();
  int value = 0;
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr != end || value <= 0) {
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

std::string strip_control_chars(std::string_view text) {
  std::string clean;
  clean.reserve(text.size());
  for (const char ch : text) {
    if (static_cast<unsigned char>(ch) >= 0x20U && ch != '\x7F') {
      clean.push_back(ch);
    }
  }
  return clean;
}

bool is_safe_child_filename(std::string_view name) noexcept {
  if (name.empty() || name.size() > 200U || name == "." || name == "..") {
    return false;
  }
  if (name.find("..") != std::string_view::npos) {
    return false;
  }
  for (const unsigned char ch : name) {
    if (ch < 0x20U || ch == 0x7FU || ch == '/' || ch == '\\' || ch == ':' ||
        ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' ||
        ch == '|') {
      return false;
    }
  }
  return true;
}

std::string sanitize_export_filename(std::string_view raw,
                                     bool force_mp4_ext) {
  std::filesystem::path p = utf8_to_path(raw);
  std::string fname = strip_control_chars(path_to_utf8(p.filename()));
  while (!fname.empty() && (fname.front() == '.' || fname.front() == ' ')) {
    fname.erase(fname.begin());
  }
  if (!is_safe_child_filename(fname)) {
    fname = "SkyrimCinemaExport.mp4";
  }
  if (force_mp4_ext && to_lower_copy(std::filesystem::path{fname}.extension().string()) != ".mp4") {
    fname += ".mp4";
  }
  return fname;
}

bool parse_bounded_json_file(const std::filesystem::path &path,
                             std::size_t max_bytes, int max_depth,
                             nlohmann::json &out_doc) noexcept {
  try {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      return false;
    }
    std::string raw(max_bytes + 1U, '\0');
    in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    if (in.bad()) {
      return false;
    }
    raw.resize(static_cast<std::size_t>(in.gcount()));
    if (raw.size() > max_bytes) {
      return false;
    }
    out_doc = nlohmann::json::parse(
        raw,
        [max_depth](int depth, nlohmann::json::parse_event_t,
                    nlohmann::json &) {
          if (depth > max_depth) {
            throw std::runtime_error("JSON nesting depth exceeded.");
          }
          return true;
        });
    return out_doc.is_object();
  } catch (...) {
    return false;
  }
}

bool atomic_write_text_file(const std::filesystem::path &path,
                            std::string_view contents) noexcept {
  try {
    if (path.has_parent_path()) {
      std::error_code ec;
      std::filesystem::create_directories(path.parent_path(), ec);
    }
    static std::atomic<std::uint64_t> tmp_seq{1ULL};
    const std::string pid = std::to_string(GetCurrentProcessId());
    std::filesystem::path tmp;
    HANDLE hfile = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 16; ++attempt) {
      tmp = path;
      tmp += ".tmp-" + pid + "-" +
             std::to_string(tmp_seq.fetch_add(1ULL, std::memory_order_relaxed));
      hfile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
      if (hfile != INVALID_HANDLE_VALUE) {
        break;
      }
      if (GetLastError() != ERROR_FILE_EXISTS) {
        return false;
      }
    }
    if (hfile == INVALID_HANDLE_VALUE) {
      return false;
    }

    DWORD err = ERROR_SUCCESS;
    std::size_t written_total = 0;
    while (written_total < contents.size()) {
      const DWORD chunk = static_cast<DWORD>(
          std::min<std::size_t>(contents.size() - written_total, 1U << 20U));
      DWORD written = 0;
      if (!WriteFile(hfile, contents.data() + written_total, chunk, &written,
                     nullptr)) {
        err = GetLastError();
        break;
      }
      if (written == 0) {
        err = ERROR_WRITE_FAULT;
        break;
      }
      written_total += written;
    }
    if (err == ERROR_SUCCESS && !FlushFileBuffers(hfile)) {
      err = GetLastError();
    }
    if (!CloseHandle(hfile) && err == ERROR_SUCCESS) {
      err = GetLastError();
    }
    if (err == ERROR_SUCCESS &&
        !MoveFileExW(tmp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      err = GetLastError();
    }
    if (err != ERROR_SUCCESS) {
      DeleteFileW(tmp.c_str());
      return false;
    }
    return true;
  } catch (...) {
    return false;
  }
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
  default_screenshots_dir_ = default_takes_dir_.parent_path() / "Screenshots";

  settings_ = load_director_settings(ini_path_);
  if (settings_.export_config.output_folder.empty()) {
    settings_.export_config.output_folder = path_to_utf8(default_export_dir_);
  }
  if (settings_.storage_config.takes_folder.empty()) {
    settings_.storage_config.takes_folder = path_to_utf8(default_takes_dir_);
  }
  if (settings_.storage_config.screenshots_folder.empty()) {
    settings_.storage_config.screenshots_folder =
        path_to_utf8(default_screenshots_dir_);
  }
  if (settings_.project_config.project_file.empty()) {
    settings_.project_config.project_file = path_to_utf8(
        resolved_export_dir() / "SkyrimCinemaProject.scproj.json");
  }
  sync_text_buffers_from_settings();
  apply_workspace_from_settings(false);
  apply_workflow_defaults_on_init();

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
  preflight_conditions_.camera_motion_supported = true;
  preflight_conditions_.limitations_acknowledged = true;
  preflight_conditions_.actors = {1, 2};

  {
    std::lock_guard<std::mutex> lock(bg_mutex_);
    if (!bg_started_) {
      bg_stop_ = false;
      bg_started_ = true;
      bg_worker_ = std::thread(&DirectorUI::bg_worker_loop, this);
    }
  }

  select_source_take(takes_.empty() ? -1 : static_cast<int>(takes_.size()) - 1);
  sync_sequence_transport();
}

void DirectorUI::shutdown() noexcept {
  try {
    {
      std::thread to_join;
      {
        std::lock_guard<std::mutex> lock(bg_mutex_);
        if (bg_started_) {
          bg_stop_ = true;
          bg_cv_.notify_all();
          to_join = std::move(bg_worker_);
          bg_started_ = false;
        }
      }
      if (to_join.joinable()) {
        to_join.join();
      }
    }
    if (capture_clock_.state() == CaptureState::recording ||
        capture_clock_.state() == CaptureState::interrupted_partial) {
      std::string stop_msg;
      (void)stop_recording(false, &stop_msg);
    }
    {
      const DWORD tid = picker_tid_.load(std::memory_order_acquire);
      if (tid != 0) {
        EnumThreadWindows(
            tid,
            [](HWND h, LPARAM) -> BOOL {
              PostMessageW(h, WM_CLOSE, 0, 0);
              return TRUE;
            },
            0);
      }
      if (picker_thread_.joinable()) {
        picker_thread_.join();
      }
    }
    audio_capture_.stop();
    audio_playback_.shutdown();
    replay_session_.shutdown();
    video_exporter_.shutdown();
    video_player_.shutdown();
    release_cam_thumb_gpu();
    std::uint64_t dummy_bytes = 0;
    std::string dummy_err;
    (void)video_recorder_.stop(&dummy_bytes, &dummy_err);
  } catch (...) {
  }
}

void DirectorUI::launch_path_picker(PickerTarget target,
                                    const std::filesystem::path &initial_dir) {
  if (target == PickerTarget::none ||
      picker_open_.load(std::memory_order_acquire)) {
    return;
  }
  if (picker_thread_.joinable()) {
    picker_thread_.join();
  }

  std::filesystem::path seed_dir = initial_dir;
  if (target == PickerTarget::project_file && seed_dir.has_extension()) {
    seed_dir = seed_dir.parent_path();
  }
  std::error_code ec;
  if (!seed_dir.empty()) {
    std::filesystem::create_directories(seed_dir, ec);
  }

  picker_open_.store(true, std::memory_order_release);
  picker_thread_ = std::thread([this, target, seed_dir]() {
    picker_tid_.store(GetCurrentThreadId(), std::memory_order_release);
    struct PickerGuard {
      std::atomic<bool> &open_flag;
      std::atomic<unsigned long> &tid_ref;
      ~PickerGuard() {
        tid_ref.store(0, std::memory_order_release);
        open_flag.store(false, std::memory_order_release);
      }
    } guard{picker_open_, picker_tid_};

    const HRESULT hr_co = CoInitializeEx(
        nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::string chosen_utf8;

    auto run_dialog = [&]() {
      if (target == PickerTarget::project_file) {
        IFileSaveDialog *pfd = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr,
                                    CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) ||
            pfd == nullptr) {
          return;
        }
        DWORD opts = 0;
        if (SUCCEEDED(pfd->GetOptions(&opts))) {
          pfd->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                          FOS_OVERWRITEPROMPT);
        }
        static constexpr COMDLG_FILTERSPEC kFilters[] = {
            {L"Skyrim Cinema Project (*.scproj.json)", L"*.scproj.json"},
            {L"JSON Files (*.json)", L"*.json"},
        };
        pfd->SetFileTypes(2, kFilters);
        pfd->SetDefaultExtension(L"scproj.json");
        pfd->SetFileName(L"SkyrimCinemaProject.scproj.json");
        pfd->SetTitle(L"Select Project / EDL File");
        if (!seed_dir.empty()) {
          IShellItem *folder = nullptr;
          if (SUCCEEDED(SHCreateItemFromParsingName(
                  seed_dir.c_str(), nullptr, IID_PPV_ARGS(&folder))) &&
              folder != nullptr) {
            pfd->SetFolder(folder);
            folder->Release();
          }
        }
        if (SUCCEEDED(pfd->Show(nullptr))) {
          IShellItem *item = nullptr;
          if (SUCCEEDED(pfd->GetResult(&item)) && item != nullptr) {
            PWSTR psz = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) &&
                psz != nullptr) {
              chosen_utf8 = path_to_utf8(std::filesystem::path(psz));
              CoTaskMemFree(psz);
            }
            item->Release();
          }
        }
        pfd->Release();
      } else {
        IFileOpenDialog *pfd = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                    CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) ||
            pfd == nullptr) {
          return;
        }
        DWORD opts = 0;
        if (SUCCEEDED(pfd->GetOptions(&opts))) {
          pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                          FOS_PATHMUSTEXIST);
        }
        pfd->SetTitle(target == PickerTarget::takes_folder
                          ? L"Select Recorded Takes Folder"
                          : (target == PickerTarget::screenshots_folder
                                 ? L"Select Screenshots Folder"
                                 : L"Select Export Output Folder"));
        if (!seed_dir.empty()) {
          IShellItem *folder = nullptr;
          if (SUCCEEDED(SHCreateItemFromParsingName(
                  seed_dir.c_str(), nullptr, IID_PPV_ARGS(&folder))) &&
              folder != nullptr) {
            pfd->SetFolder(folder);
            folder->Release();
          }
        }
        if (SUCCEEDED(pfd->Show(nullptr))) {
          IShellItem *item = nullptr;
          if (SUCCEEDED(pfd->GetResult(&item)) && item != nullptr) {
            PWSTR psz = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) &&
                psz != nullptr) {
              chosen_utf8 = path_to_utf8(std::filesystem::path(psz));
              CoTaskMemFree(psz);
            }
            item->Release();
          }
        }
        pfd->Release();
      }
    };

    if (SUCCEEDED(hr_co) || hr_co == RPC_E_CHANGED_MODE) {
      run_dialog();
      if (SUCCEEDED(hr_co)) {
        CoUninitialize();
      }
    }

    if (!chosen_utf8.empty()) {
      std::lock_guard<std::mutex> lock(picker_mutex_);
      picker_done_target_ = target;
      picker_done_path_ = std::move(chosen_utf8);
    }
  });
}

void DirectorUI::drain_picker_result() {
  PickerTarget target = PickerTarget::none;
  std::string chosen;
  {
    std::lock_guard<std::mutex> lock(picker_mutex_);
    if (picker_done_target_ != PickerTarget::none) {
      target = picker_done_target_;
      chosen = std::move(picker_done_path_);
      picker_done_target_ = PickerTarget::none;
      picker_done_path_.clear();
    }
  }
  if (target == PickerTarget::none || chosen.empty()) {
    return;
  }

  auto copy_buf = [](char *dst, std::size_t dst_cap, const std::string &src) {
    std::memset(dst, 0, dst_cap);
    const auto n = std::min<std::size_t>(src.size(), dst_cap - 1);
    std::memcpy(dst, src.data(), n);
  };

  if (target == PickerTarget::export_folder) {
    settings_.export_config.output_folder = chosen;
    copy_buf(export_folder_buf_, sizeof(export_folder_buf_), chosen);
    save_settings_safe("Updated Export folder from folder browser.");
    scan_exports_directory();
  } else if (target == PickerTarget::takes_folder) {
    settings_.storage_config.takes_folder = chosen;
    copy_buf(takes_folder_buf_, sizeof(takes_folder_buf_), chosen);
    save_settings_safe("Updated Takes folder from folder browser.");
    scan_takes_directory();
    refresh_storage_status();
  } else if (target == PickerTarget::screenshots_folder) {
    settings_.storage_config.screenshots_folder = chosen;
    copy_buf(screenshots_folder_buf_, sizeof(screenshots_folder_buf_), chosen);
    save_settings_safe("Updated Screenshots folder from folder browser.");
    scan_takes_directory();
  } else if (target == PickerTarget::project_file) {
    settings_.project_config.project_file = chosen;
    copy_buf(project_path_buf_, sizeof(project_path_buf_), chosen);
    status_banner_ = "Selected project path: " + chosen;
  }
}

void DirectorUI::apply_scenario_settings(const DevScenario &sc,
                                         bool arm_motion_on_rec) {
  if (profiles_.empty()) {
    return;
  }

  if (!sc.profile_id.empty()) {
    for (int i = 0; i < static_cast<int>(profiles_.size()); ++i) {
      if (profiles_[static_cast<std::size_t>(i)].id == sc.profile_id) {
        selected_profile_ = i;
        break;
      }
    }
  }
  selected_profile_ =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  auto &prof = profiles_[static_cast<std::size_t>(selected_profile_)];
  if (static_cast<std::size_t>(selected_profile_) < baseline_profiles_.size()) {
    prof.rigs = baseline_profiles_[static_cast<std::size_t>(selected_profile_)].rigs;
  }
  if (!prof.rigs.empty()) {
    selected_rig_ = std::clamp(sc.selected_rig, 0,
                               static_cast<int>(prof.rigs.size()) - 1);
  } else {
    selected_rig_ = 0;
  }
  rig_label_synced_profile_ = -1;
  op_state_.slot_locks.fill(CameraSlotLockState{});

  if (!prof.rigs.empty()) {
    auto &rig = prof.rigs[static_cast<std::size_t>(selected_rig_)];
    if (!sc.rig_anchor.empty()) {
      rig.anchor = sc.rig_anchor;
    }
    if (!sc.rig_motion.empty()) {
      rig.motion = sc.rig_motion;
    }
    if (sc.has_initial_offset) {
      rig.offset = sc.initial_offset;
    }
    if (sc.has_initial_rotation) {
      rig.rotation_degrees = sc.initial_rotation_deg;
    }
    if (std::abs(sc.initial_roll_deg) > 1e-4F) {
      rig.rotation_degrees.y = std::clamp(sc.initial_roll_deg, -45.0F, 45.0F);
    }
    if (sc.initial_focal_length_mm >= kMinFocalLengthMm) {
      rig.fov_degrees =
          focal_length_mm_to_fov_deg(sc.initial_focal_length_mm);
    }
  }

  if (sc.player_pov_free) {
    op_state_.camera_mode = PlayableCameraMode::player_pov_free;
    op_state_.walkable_follow_mode = false;
    live_camera_preview_ = false;
  } else if (sc.walkable_follow) {
    op_state_.camera_mode = PlayableCameraMode::third_person_follow;
    op_state_.walkable_follow_mode = true;
    live_camera_preview_ = false;
  } else {
    op_state_.camera_mode = PlayableCameraMode::free_rig;
    op_state_.walkable_follow_mode = false;
    live_camera_preview_ = sc.live_camera_preview;
  }
  op_state_.hide_game_hud_on_rec = sc.hide_game_hud_on_rec;
  op_state_.sync_first_person_fov = sc.sync_first_person_fov;
  op_state_.pov_override_fov = sc.pov_override_fov;
  op_state_.dutch_roll_deg = std::clamp(sc.initial_roll_deg, -45.0F, 45.0F);
  last_dev_pov_snap_.clear();
  dev_fast_damping_ = false;
  if (sc.initial_pov == "first_person") {
    pending_one_shot_pov_cmd_ = 1;
  } else if (sc.initial_pov == "third_person") {
    pending_one_shot_pov_cmd_ = 2;
  } else {
    pending_one_shot_pov_cmd_ = 0;
  }
  op_state_.active = false;
  op_state_.lens.enabled = sc.lens_fx_enabled;
  op_state_.lens.auto_focus = sc.auto_focus;
  op_state_.lens.focus_distance = sc.initial_focus_distance;
  op_state_.lens.f_stop = sc.initial_f_stop;

  auto copy_str = [](char *dst, std::size_t cap, const std::string &src) {
    if (dst == nullptr || cap == 0U) {
      return;
    }
    std::memset(dst, 0, cap);
    const std::size_t n = std::min<std::size_t>(src.size(), cap - 1U);
    if (n > 0U) {
      std::memcpy(dst, src.data(), n);
    }
  };

  if (!sc.take_label.empty()) {
    copy_str(take_label_buf_, sizeof(take_label_buf_), sc.take_label);
  }
  if (!sc.export_filename.empty()) {
    copy_str(export_filename_buf_, sizeof(export_filename_buf_),
             sc.export_filename);
  }

  settings_.export_config.master_fade_in_sec = sc.master_fade_in_sec;
  settings_.export_config.master_fade_out_sec = sc.master_fade_out_sec;
  settings_.export_config.title_text = sc.lower_third_text;
  settings_.export_config.title_subtitle = sc.lower_third_subtitle;
  settings_.export_config.title_start_sec = sc.lower_third_start_sec;
  settings_.export_config.title_duration_sec = sc.lower_third_duration_sec;
  settings_.export_config.title_fade_sec = sc.lower_third_fade_sec;
  settings_.export_config.title_position = sc.lower_third_position;
  settings_.export_config.title_offset_x_pct = sc.lower_third_offset_x_pct;
  settings_.export_config.title_offset_y_pct = sc.lower_third_offset_y_pct;
  settings_.export_config.title_scale = sc.lower_third_scale;
  settings_.export_config.title_box_opacity = sc.lower_third_box_opacity;
  settings_.export_config.title_accent_theme = sc.lower_third_accent_theme;
  settings_.export_config.title_safe_margin = sc.lower_third_safe_margin;
  copy_str(title_overlay_buf_, sizeof(title_overlay_buf_), sc.lower_third_text);
  copy_str(title_subtitle_buf_, sizeof(title_subtitle_buf_),
           sc.lower_third_subtitle);

  if (sc.resolution_preset == "720p") {
    capture_res_preset_ = 2;
    settings_.export_config.width = 1280;
    settings_.export_config.height = 720;
  } else if (sc.resolution_preset == "1920x1200") {
    capture_res_preset_ = 0;
    settings_.export_config.width = 1920;
    settings_.export_config.height = 1200;
  } else if (sc.resolution_preset == "1440p") {
    capture_res_preset_ = 1;
    settings_.export_config.width = 2560;
    settings_.export_config.height = 1440;
  } else if (sc.resolution_preset == "4k") {
    capture_res_preset_ = 1;
    settings_.export_config.width = 3840;
    settings_.export_config.height = 2160;
  } else {
    capture_res_preset_ = 1;
    settings_.export_config.width = 1920;
    settings_.export_config.height = 1080;
  }

  if (arm_motion_on_rec) {
    if (&sc != &dev_scenario_) {
      dev_scenario_ = sc;
    }
    dev_scenario_armed_ = true;
    dev_scenario_applied_ = true;
    status_banner_ = "[SHOT ARMED] " + sc.name + " | Press " +
                     format_hotkey(settings_.rec_start_hotkey) + " to Record.";
    show_hud_toast(status_banner_, 6.0);
    spdlog::info("[SHOT LIBRARY / DEV] Armed '{}' (profile='{}', rig={}, "
                 "keyframes={}, export='{}').",
                 sc.name, prof.id, selected_rig_, sc.keyframes.size(),
                 sc.export_filename);
  } else {
    dev_scenario_armed_ = false;
    dev_scenario_applied_ = false;
    status_banner_ = "[SHOT LOADED] " + sc.name + " (Profile: " + prof.id + ")";
    show_hud_toast(status_banner_, 4.0);
    spdlog::info("[SHOT LIBRARY] Loaded static preset '{}' (profile='{}', rig={}).",
                 sc.name, prof.id, selected_rig_);
  }
}

void DirectorUI::apply_dev_scenario_to_ui() {
  if (!dev_scenario_armed_ || profiles_.empty()) {
    return;
  }
  apply_scenario_settings(dev_scenario_, true);
}

void DirectorUI::arm_dev_scenario(const DevScenario &scenario) {
  dev_scenario_ = scenario;
  dev_scenario_armed_ = true;
  dev_scenario_applied_ = false;
  apply_dev_scenario_to_ui();
}

void DirectorUI::on_game_loaded() {
  if (!dev_scenario_armed_) {
    return;
  }
  apply_dev_scenario_to_ui();
}

void DirectorUI::capture_current_as_keyframe() {
  if (profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  const auto &prof = profiles_[static_cast<std::size_t>(p_idx)];
  if (prof.rigs.empty()) {
    return;
  }
  const int r_idx =
      std::clamp(selected_rig_, 0, static_cast<int>(prof.rigs.size()) - 1);
  const auto &active_rig = prof.rigs[static_cast<std::size_t>(r_idx)];

  if (authored_keyframes_.empty() || !has_authored_kf_baseline_) {
    authored_kf_baseline_ = active_rig;
    has_authored_kf_baseline_ = true;
  }

  DevScenarioKeyframe kf{};
  kf.time_sec = std::clamp(static_cast<double>(kf_next_time_sec_), 0.0, 120.0);
  kf.offset_delta = Vector3{
      active_rig.offset.x - authored_kf_baseline_.offset.x,
      active_rig.offset.y - authored_kf_baseline_.offset.y,
      active_rig.offset.z - authored_kf_baseline_.offset.z};
  kf.rotation_delta_deg = Vector3{
      active_rig.rotation_degrees.x - authored_kf_baseline_.rotation_degrees.x,
      0.0F,
      active_rig.rotation_degrees.z - authored_kf_baseline_.rotation_degrees.z};
  kf.focal_length_mm = std::clamp(
      fov_deg_to_focal_length_mm(active_rig.fov_degrees), kMinFocalLengthMm,
      kMaxFocalLengthMm);
  kf.focus_distance = std::clamp(op_state_.lens.focus_distance, 15.0F, 4000.0F);
  kf.f_stop = std::clamp(op_state_.lens.f_stop, 1.4F, 16.0F);
  kf.switch_rig_index = r_idx;
  kf.easing =
      static_cast<KeyframeEasing>(std::clamp(kf_easing_idx_, 0, 4));
  kf.roll_deg = std::clamp(op_state_.dutch_roll_deg, -45.0F, 45.0F);
  if (kf_pov_snap_idx_ == 1) {
    kf.pov_snap = "first_person";
  } else if (kf_pov_snap_idx_ == 2) {
    kf.pov_snap = "third_person";
  }

  authored_keyframes_.push_back(std::move(kf));
  std::stable_sort(authored_keyframes_.begin(), authored_keyframes_.end(),
                   [](const DevScenarioKeyframe &a,
                      const DevScenarioKeyframe &b) {
                     return a.time_sec < b.time_sec;
                   });
  kf_next_time_sec_ = std::min(120.0F, kf_next_time_sec_ + 4.0F);
  status_banner_ = "[KEYFRAME ADDED] " +
                   std::to_string(authored_keyframes_.size()) +
                   " key(s) in Choreography Studio.";
}

DevScenario DirectorUI::build_authored_shot_scenario() const {
  DevScenario sc{};
  static constexpr std::array<const char *, 5> kCatKeys = {
      "scale", "moves", "lens", "special", "multicam"};
  sc.category =
      kCatKeys[static_cast<std::size_t>(std::clamp(kf_category_idx_, 0, 4))];

  std::string clean_name = strip_control_chars(custom_shot_name_buf_);
  if (clean_name.empty()) {
    clean_name = "Custom Keyframed Shot";
  }
  if (clean_name.size() > 120U) {
    clean_name.resize(120U);
  }
  sc.name = clean_name;
  sc.id = "custom_" + sanitize_shot_id(clean_name);
  if (sc.id.size() > 60U) {
    sc.id.resize(60U);
  }
  sc.description = "Custom authored shot (" +
                   std::to_string(authored_keyframes_.size()) +
                   " keyframes).";
  sc.autoload_save = "most_recent";

  CameraRig base = authored_kf_baseline_;
  if (!profiles_.empty()) {
    const int p_idx =
        std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
    const auto &prof = profiles_[static_cast<std::size_t>(p_idx)];
    sc.profile_id = prof.id;
    if (!prof.rigs.empty()) {
      const int r_idx =
          std::clamp(selected_rig_, 0, static_cast<int>(prof.rigs.size()) - 1);
      sc.selected_rig = r_idx;
      if (!has_authored_kf_baseline_) {
        base = prof.rigs[static_cast<std::size_t>(r_idx)];
      }
    }
  }

  sc.rig_anchor = base.anchor;
  sc.rig_motion = base.motion;
  sc.has_initial_offset = true;
  sc.initial_offset = base.offset;
  sc.has_initial_rotation = true;
  sc.initial_rotation_deg = base.rotation_degrees;
  sc.initial_roll_deg = std::clamp(
      authored_keyframes_.empty() ? op_state_.dutch_roll_deg
                                  : authored_keyframes_.front().roll_deg,
      -45.0F, 45.0F);
  sc.player_pov_free =
      (op_state_.camera_mode == PlayableCameraMode::player_pov_free);
  sc.walkable_follow =
      (op_state_.camera_mode == PlayableCameraMode::third_person_follow);
  sc.live_camera_preview = (!sc.player_pov_free && !sc.walkable_follow);
  sc.hide_game_hud_on_rec = op_state_.hide_game_hud_on_rec;
  sc.sync_first_person_fov = op_state_.sync_first_person_fov;
  sc.pov_override_fov = op_state_.pov_override_fov;
  sc.lens_fx_enabled = op_state_.lens.enabled;
  sc.auto_focus = op_state_.lens.auto_focus;
  sc.initial_focal_length_mm =
      authored_keyframes_.empty()
          ? std::clamp(fov_deg_to_focal_length_mm(base.fov_degrees),
                       kMinFocalLengthMm, kMaxFocalLengthMm)
          : authored_keyframes_.front().focal_length_mm;
  sc.initial_focus_distance =
      authored_keyframes_.empty()
          ? std::clamp(op_state_.lens.focus_distance, 15.0F, 4000.0F)
          : authored_keyframes_.front().focus_distance;
  sc.initial_f_stop =
      authored_keyframes_.empty()
          ? std::clamp(op_state_.lens.f_stop, 1.4F, 16.0F)
          : authored_keyframes_.front().f_stop;

  sc.take_label = sc.name;
  sc.export_filename = sc.id + ".mp4";
  sc.master_fade_in_sec =
      std::clamp(settings_.export_config.master_fade_in_sec, 0.0F, 3.0F);
  sc.master_fade_out_sec =
      std::clamp(settings_.export_config.master_fade_out_sec, 0.0F, 3.0F);
  sc.lower_third_text = settings_.export_config.title_text.empty()
                            ? sc.name
                            : settings_.export_config.title_text;
  sc.lower_third_subtitle = settings_.export_config.title_subtitle;
  sc.lower_third_start_sec = settings_.export_config.title_start_sec;
  sc.lower_third_duration_sec = settings_.export_config.title_duration_sec;
  sc.lower_third_fade_sec = settings_.export_config.title_fade_sec;
  sc.lower_third_position = settings_.export_config.title_position;
  sc.lower_third_offset_x_pct = settings_.export_config.title_offset_x_pct;
  sc.lower_third_offset_y_pct = settings_.export_config.title_offset_y_pct;
  sc.lower_third_scale = settings_.export_config.title_scale;
  sc.lower_third_box_opacity = settings_.export_config.title_box_opacity;
  sc.lower_third_accent_theme = settings_.export_config.title_accent_theme;
  sc.lower_third_safe_margin = settings_.export_config.title_safe_margin;
  sc.keyframes = authored_keyframes_;
  return sc;
}

bool DirectorUI::save_authored_shot_to_library() {
  if (profiles_dir_.empty()) {
    return false;
  }
  try {
    const std::filesystem::path shots_dir = profiles_dir_ / "shots";
    std::error_code ec;
    std::filesystem::create_directories(shots_dir, ec);

    DevScenario sc = build_authored_shot_scenario();
    std::string base_id = sc.id;
    if (base_id.size() > 54U) {
      base_id.resize(54U);
    }
    std::string cand_id = base_id;
    int suffix = 2;
    auto id_exists = [&](std::string_view candidate) {
      if (std::filesystem::exists(shots_dir / (std::string{candidate} + ".json"),
                                  ec)) {
        return true;
      }
      for (const auto &sh : shot_library_) {
        if (sh.id == candidate) {
          return true;
        }
      }
      return false;
    };
    while (id_exists(cand_id) && suffix < 100) {
      cand_id = base_id + "_" + std::to_string(suffix++);
    }
    sc.id = cand_id;
    sc.export_filename = cand_id + ".mp4";

    const std::filesystem::path dst = shots_dir / (sc.id + ".json");
    save_dev_scenario(sc, dst);
    shot_library_ = load_shot_library(shots_dir);
    for (int idx = 0; idx < static_cast<int>(shot_library_.size()); ++idx) {
      if (shot_library_[static_cast<std::size_t>(idx)].id == sc.id) {
        selected_shot_index_ = idx;
        break;
      }
    }
    status_banner_ = "[SHOT SAVED] " + sc.name + " (" + sc.id + ".json)";
    show_hud_toast(status_banner_, 5.0);
    spdlog::info("[KEYFRAME STUDIO] Saved custom shot '{}' -> '{}'.", sc.name,
                 dst.string());
    return true;
  } catch (const std::exception &ex) {
    status_banner_ = std::string{"Shot save failed: "} + ex.what();
    show_hud_toast(status_banner_, 5.0);
    return false;
  }
}

void DirectorUI::load_keyframes_into_authoring(const DevScenario &sc) {
  apply_scenario_settings(sc, false);
  authored_keyframes_ = sc.keyframes;
  has_authored_kf_baseline_ = false;
  if (!profiles_.empty()) {
    const int p_idx =
        std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
    const auto &prof = profiles_[static_cast<std::size_t>(p_idx)];
    if (!prof.rigs.empty()) {
      const int r_idx =
          std::clamp(selected_rig_, 0, static_cast<int>(prof.rigs.size()) - 1);
      authored_kf_baseline_ = prof.rigs[static_cast<std::size_t>(r_idx)];
      has_authored_kf_baseline_ = true;
    }
  }
  std::memset(custom_shot_name_buf_, 0, sizeof(custom_shot_name_buf_));
  const std::string edit_title = sc.name + " (Edit)";
  const std::size_t n = std::min<std::size_t>(
      edit_title.size(), sizeof(custom_shot_name_buf_) - 1U);
  if (n > 0U) {
    std::memcpy(custom_shot_name_buf_, edit_title.data(), n);
  }
  if (sc.category == "scale") {
    kf_category_idx_ = 0;
  } else if (sc.category == "moves") {
    kf_category_idx_ = 1;
  } else if (sc.category == "lens") {
    kf_category_idx_ = 2;
  } else if (sc.category == "special") {
    kf_category_idx_ = 3;
  } else if (sc.category == "multicam") {
    kf_category_idx_ = 4;
  }
  kf_preview_scrub_sec_ = 0.0F;
  kf_next_time_sec_ =
      authored_keyframes_.empty()
          ? 0.0F
          : std::min(120.0F,
                     static_cast<float>(authored_keyframes_.back().time_sec) +
                         4.0F);
  status_banner_ = "[KEYFRAME STUDIO] Loaded " +
                   std::to_string(authored_keyframes_.size()) +
                   " keyframes from '" + sc.name + "'.";
}

const CameraProfile *DirectorUI::active_profile() const noexcept {
  if (profiles_.empty()) {
    return nullptr;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  return &profiles_[static_cast<std::size_t>(p_idx)];
}

CameraProfile DirectorUI::preflight_profile_snapshot(
    const CameraProfile &source) {
  if (!source.builtin) {
    return source;
  }
  CameraProfile session = source;
  session.id = "session-" + source.id;
  session.builtin = false;
  return session;
}

const CameraRig *DirectorUI::active_rig() const noexcept {
  const CameraProfile *prof = active_profile();
  if (prof == nullptr || prof->rigs.empty()) {
    return nullptr;
  }
  const int r_idx =
      std::clamp(selected_rig_, 0, static_cast<int>(prof->rigs.size()) - 1);
  return &prof->rigs[static_cast<std::size_t>(r_idx)];
}

void DirectorUI::enqueue_waveform_extraction(std::string take_id,
                                             std::filesystem::path mp4_path) {
  if (take_id.empty() || mp4_path.empty()) {
    return;
  }
  std::lock_guard<std::mutex> lock(bg_mutex_);
  if (!bg_started_ || bg_stop_) {
    return;
  }
  bg_waveform_queue_.push_back(
      WaveformJob{std::move(take_id), std::move(mp4_path)});
  bg_cv_.notify_one();
}

void DirectorUI::invalidate_bg_waveform(const std::filesystem::path &mp4_path) {
  if (mp4_path.empty()) {
    return;
  }
  std::unique_lock<std::mutex> lock(bg_mutex_);
  if (!bg_started_ || bg_stop_) {
    bg_waveform_queue_.clear();
    return;
  }
  std::error_code ec;
  const auto target_canon = std::filesystem::weakly_canonical(mp4_path, ec);
  auto matches = [&](const std::filesystem::path &p) {
    if (p == mp4_path) {
      return true;
    }
    if (!ec && !p.empty()) {
      std::error_code e2;
      return std::filesystem::weakly_canonical(p, e2) == target_canon;
    }
    return false;
  };
  bg_waveform_queue_.erase(
      std::remove_if(bg_waveform_queue_.begin(), bg_waveform_queue_.end(),
                     [&](const WaveformJob &j) { return matches(j.mp4_path); }),
      bg_waveform_queue_.end());
  bg_cv_.wait(lock, [&]() {
    return bg_stop_ || !matches(bg_active_waveform_path_);
  });
}

void DirectorUI::drain_bg_results() {
  std::vector<WaveformResult> wres;
  std::vector<ScreenshotResult> sres;
  bool have_storage = false;
  StorageStatus live_storage{};
  {
    std::lock_guard<std::mutex> lock(bg_mutex_);
    if (!bg_waveform_results_.empty()) {
      wres.swap(bg_waveform_results_);
    }
    if (!bg_screenshot_results_.empty()) {
      sres.swap(bg_screenshot_results_);
    }
    if (bg_storage_ready_) {
      live_storage = std::move(bg_storage_result_);
      bg_storage_ready_ = false;
      have_storage = true;
    }
  }
  for (auto &wr : wres) {
    for (auto &t : takes_) {
      if (t.id == wr.take_id && t.mp4_path == wr.mp4_path) {
        t.waveform_peaks = std::move(wr.peaks);
        break;
      }
    }
  }
  if (!sres.empty()) {
    for (const auto &sr : sres) {
      if (sr.ok) {
        status_banner_ =
            "Saved screenshot '" + path_to_utf8(sr.path.filename()) + "'.";
        show_hud_toast(status_banner_, 3.5);
      } else {
        status_banner_ =
            "Screenshot failed" +
            (sr.error.empty() ? std::string{"."} : (": " + sr.error));
        show_hud_toast(status_banner_, 3.5);
      }
    }
    scan_takes_directory();
  }
  if (have_storage) {
    if (capture_clock_.state() == CaptureState::recording &&
        active_take_bytes_ > 0) {
      const std::uint64_t effective_used =
          live_storage.used_by_takes_bytes + active_take_bytes_;
      const std::uint64_t effective_free =
          (live_storage.free_disk_bytes > active_take_bytes_)
              ? (live_storage.free_disk_bytes - active_take_bytes_)
              : 0ULL;
      live_storage = evaluate_storage_budget(
          effective_used, live_storage.take_count,
          settings_.storage_config.max_storage_gb, effective_free,
          settings_.storage_config.min_free_disk_gb,
          live_storage.disk_query_ok);
    }
    storage_status_ = std::move(live_storage);
    preflight_conditions_.storage_budget_available =
        (storage_status_.health != StorageHealth::full);
    if (storage_status_.health != StorageHealth::full) {
      full_alert_latched_ = false;
    }
  }
}

void DirectorUI::bg_worker_loop() {
  for (;;) {
    bool do_storage = false;
    std::filesystem::path st_dir;
    double st_max = 10.0;
    double st_min = 2.0;

    bool do_wave = false;
    WaveformJob wave_job;
    bool do_shot = false;
    ScreenshotJob shot_job;

    {
      std::unique_lock<std::mutex> lock(bg_mutex_);
      bg_cv_.wait(lock, [this]() {
        return bg_stop_ || bg_storage_req_ || !bg_screenshot_queue_.empty() ||
               !bg_waveform_queue_.empty() || !bg_stress_csv_lines_.empty();
      });
      if (bg_stop_) {
        bg_active_waveform_path_.clear();
        bg_cv_.notify_all();
        break;
      }
      if (!bg_stress_csv_lines_.empty() && !bg_stress_csv_path_.empty()) {
        std::vector<std::string> lines;
        lines.swap(bg_stress_csv_lines_);
        const std::filesystem::path csv_path = bg_stress_csv_path_;
        lock.unlock();
        try {
          std::error_code ec;
          if (!csv_path.parent_path().empty()) {
            std::filesystem::create_directories(csv_path.parent_path(), ec);
          }
          std::ofstream csv_out(csv_path, std::ios::app | std::ios::binary);
          if (csv_out) {
            for (const auto &ln : lines) {
              csv_out.write(ln.data(),
                            static_cast<std::streamsize>(ln.size()));
            }
          }
        } catch (...) {
        }
        continue;
      }
      if (bg_storage_req_) {
        do_storage = true;
        st_dir = bg_storage_takes_dir_;
        st_max = bg_max_storage_gb_;
        st_min = bg_min_free_gb_;
        bg_storage_req_ = false;
      } else if (!bg_screenshot_queue_.empty()) {
        do_shot = true;
        shot_job = std::move(bg_screenshot_queue_.front());
        bg_screenshot_queue_.pop_front();
      } else if (!bg_waveform_queue_.empty()) {
        do_wave = true;
        wave_job = std::move(bg_waveform_queue_.front());
        bg_waveform_queue_.pop_front();
        bg_active_waveform_path_ = wave_job.mp4_path;
      }
    }

    if (do_shot) {
      ScreenshotResult res{};
      try {
        std::error_code ec;
        if (!shot_job.output_dir.empty()) {
          std::filesystem::create_directories(shot_job.output_dir, ec);
        }
        if (shot_job.output_dir.empty() || ec ||
            is_reparse_point(shot_job.output_dir)) {
          res.error = "Invalid or inaccessible Screenshots folder.";
        } else {
          std::filesystem::path chosen;
          for (int idx = 0; idx < 10000; ++idx) {
            char name[32]{};
            std::snprintf(name, sizeof(name), "screencapture-%03d.png", idx);
            const auto cand = shot_job.output_dir / name;
            if (!std::filesystem::exists(cand, ec) && !ec) {
              chosen = cand;
              break;
            }
          }
          if (chosen.empty()) {
            res.error = "No free screencapture-NNN slot available.";
          } else {
            res.path = chosen;
            res.ok =
                write_png_rgba_atomic(shot_job.frame, chosen, &res.error);
          }
        }
      } catch (const std::exception &err) {
        res.error = err.what();
      } catch (...) {
        res.error = "Unknown screenshot write error.";
      }
      std::lock_guard<std::mutex> lock(bg_mutex_);
      if (!bg_stop_) {
        bg_screenshot_results_.push_back(std::move(res));
      }
    }

    if (do_storage) {
      StorageStatus res = query_live_storage_status(st_dir, st_max, st_min);
      std::lock_guard<std::mutex> lock(bg_mutex_);
      bg_storage_result_ = std::move(res);
      bg_storage_ready_ = true;
    }

    if (do_wave) {
      std::vector<float> peaks =
          extract_mp4_waveform_peaks(wave_job.mp4_path, 96ULL);
      std::lock_guard<std::mutex> lock(bg_mutex_);
      bg_active_waveform_path_.clear();
      if (!bg_stop_ && !peaks.empty()) {
        bg_waveform_results_.push_back(WaveformResult{
            std::move(wave_job.take_id), std::move(wave_job.mp4_path),
            std::move(peaks)});
      }
      bg_cv_.notify_all();
    }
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

void DirectorUI::set_force_reset_controls_callback(
    std::function<void(const char *, bool)> fn) {
  force_reset_controls_fn_ = std::move(fn);
}

void DirectorUI::set_request_input_diag_callback(std::function<void()> fn) {
  request_input_diag_fn_ = std::move(fn);
}

void DirectorUI::notify_controls_reset_toast(const char *source) {
  op_state_.dutch_roll_deg = 0.0F;
  pending_one_shot_pov_cmd_ = 0;
  status_banner_ =
      std::string{"[RESET] Skyrim controls, ControlMap & camera restored ("} +
      ((source != nullptr && source[0] != '\0') ? source : "Manual") + ").";
  show_hud_toast("[RESET] Controls, ControlMap & Camera restored to Skyrim gameplay.",
                 5.0);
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
  baseline_profiles_ = profiles_;
  for (auto &thumb : cam_thumb_rgba_) {
    thumb.clear();
  }
  cam_thumb_uploaded_rig_ = -1;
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
  shot_library_ = load_shot_library(profiles_dir_ / "shots");
  if (shot_library_.empty()) {
    selected_shot_index_ = -1;
  } else if (selected_shot_index_ < 0 ||
             selected_shot_index_ >= static_cast<int>(shot_library_.size())) {
    selected_shot_index_ = 0;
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

std::filesystem::path DirectorUI::resolved_screenshots_dir() const {
  if (!settings_.storage_config.screenshots_folder.empty()) {
    auto p = utf8_to_path(settings_.storage_config.screenshots_folder);
    if (!p.empty()) {
      return p;
    }
  }
  return default_screenshots_dir_;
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

void DirectorUI::release_cam_thumb_gpu() noexcept {
  if (live_view_srv_ != nullptr) {
    live_view_srv_->Release();
    live_view_srv_ = nullptr;
  }
  if (live_view_tex_ != nullptr) {
    live_view_tex_->Release();
    live_view_tex_ = nullptr;
  }
  live_view_w_ = 0;
  live_view_h_ = 0;
  live_view_fmt_ = 0;
  if (cam_thumb_srv_ != nullptr) {
    cam_thumb_srv_->Release();
    cam_thumb_srv_ = nullptr;
  }
  if (cam_thumb_tex_ != nullptr) {
    cam_thumb_tex_->Release();
    cam_thumb_tex_ = nullptr;
  }
  if (cam_thumb_staging_ != nullptr) {
    cam_thumb_staging_->Release();
    cam_thumb_staging_ = nullptr;
  }
  cam_thumb_staging_w_ = 0;
  cam_thumb_staging_h_ = 0;
  cam_thumb_staging_fmt_ = 0;
  cam_thumb_uploaded_rig_ = -1;
}

void DirectorUI::capture_cam_thumb_from_backbuffer(
    ID3D11Device *device, ID3D11DeviceContext *context,
    IDXGISwapChain *swap_chain) noexcept {
  const bool need_live_mirror =
      (panel_open_ref_ &&
       (show_record_live_monitor_ || popout_record_monitor_)) ||
      (op_state_.active && op_state_.view_mode == CameraViewMode::first_person);
  const bool need_staging =
      pending_cam_thumb_capture_ || pending_screenshot_capture_;
  if ((!need_live_mirror && !need_staging) || device == nullptr ||
      context == nullptr || swap_chain == nullptr) {
    return;
  }
  const bool do_thumb = pending_cam_thumb_capture_;
  const int r_idx = pending_cam_thumb_rig_;
  pending_cam_thumb_capture_ = false;
  pending_cam_thumb_rig_ = -1;
  const bool do_shot = pending_screenshot_capture_;
  pending_screenshot_capture_ = false;
  try {
    ID3D11Texture2D *bb = nullptr;
    if (FAILED(swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                     reinterpret_cast<void **>(&bb))) ||
        bb == nullptr) {
      return;
    }
    D3D11_TEXTURE2D_DESC bb_desc{};
    bb->GetDesc(&bb_desc);
    const bool is_bgra =
        (bb_desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
         bb_desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
    const bool is_rgba =
        (bb_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
         bb_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    if ((!is_bgra && !is_rgba) || bb_desc.SampleDesc.Count > 1 ||
        bb_desc.Width == 0 || bb_desc.Height == 0) {
      bb->Release();
      return;
    }

    // 1. Zero-stall GPU-to-GPU mirror for live Record Monitor / 1P Viewfinder
    if (need_live_mirror) {
      const DXGI_FORMAT srv_fmt =
          is_bgra ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
      if (live_view_tex_ == nullptr || live_view_w_ != bb_desc.Width ||
          live_view_h_ != bb_desc.Height ||
          live_view_fmt_ != static_cast<unsigned int>(srv_fmt)) {
        if (live_view_srv_ != nullptr) {
          live_view_srv_->Release();
          live_view_srv_ = nullptr;
        }
        if (live_view_tex_ != nullptr) {
          live_view_tex_->Release();
          live_view_tex_ = nullptr;
        }
        D3D11_TEXTURE2D_DESC lv_desc{};
        lv_desc.Width = bb_desc.Width;
        lv_desc.Height = bb_desc.Height;
        lv_desc.MipLevels = 1;
        lv_desc.ArraySize = 1;
        lv_desc.Format = srv_fmt;
        lv_desc.SampleDesc.Count = 1;
        lv_desc.Usage = D3D11_USAGE_DEFAULT;
        lv_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(device->CreateTexture2D(&lv_desc, nullptr,
                                            &live_view_tex_)) &&
            live_view_tex_ != nullptr &&
            SUCCEEDED(device->CreateShaderResourceView(live_view_tex_, nullptr,
                                                       &live_view_srv_)) &&
            live_view_srv_ != nullptr) {
          live_view_w_ = bb_desc.Width;
          live_view_h_ = bb_desc.Height;
          live_view_fmt_ = static_cast<unsigned int>(srv_fmt);
        } else {
          if (live_view_srv_ != nullptr) {
            live_view_srv_->Release();
            live_view_srv_ = nullptr;
          }
          if (live_view_tex_ != nullptr) {
            live_view_tex_->Release();
            live_view_tex_ = nullptr;
          }
          live_view_w_ = 0;
          live_view_h_ = 0;
          live_view_fmt_ = 0;
        }
      }
      if (live_view_tex_ != nullptr) {
        context->CopyResource(live_view_tex_, bb);
      }
    }

    const bool valid_thumb_rig =
        do_thumb && r_idx >= 0 && r_idx < static_cast<int>(kMaxProfileRigs);
    if (!valid_thumb_rig && !do_shot) {
      bb->Release();
      return;
    }

    if (cam_thumb_staging_ == nullptr ||
        cam_thumb_staging_w_ != bb_desc.Width ||
        cam_thumb_staging_h_ != bb_desc.Height ||
        cam_thumb_staging_fmt_ != static_cast<unsigned int>(bb_desc.Format)) {
      if (cam_thumb_staging_ != nullptr) {
        cam_thumb_staging_->Release();
        cam_thumb_staging_ = nullptr;
      }
      D3D11_TEXTURE2D_DESC st_desc = bb_desc;
      st_desc.MipLevels = 1;
      st_desc.ArraySize = 1;
      st_desc.Usage = D3D11_USAGE_STAGING;
      st_desc.BindFlags = 0;
      st_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      st_desc.MiscFlags = 0;
      if (FAILED(device->CreateTexture2D(&st_desc, nullptr,
                                         &cam_thumb_staging_)) ||
          cam_thumb_staging_ == nullptr) {
        bb->Release();
        return;
      }
      cam_thumb_staging_w_ = bb_desc.Width;
      cam_thumb_staging_h_ = bb_desc.Height;
      cam_thumb_staging_fmt_ = static_cast<unsigned int>(bb_desc.Format);
    }

    context->CopyResource(cam_thumb_staging_, bb);
    bb->Release();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(cam_thumb_staging_, 0, D3D11_MAP_READ, 0,
                               &mapped)) &&
        mapped.pData != nullptr) {
      if (valid_thumb_rig) {
        auto &dst = cam_thumb_rgba_[static_cast<std::size_t>(r_idx)];
        dst.resize(static_cast<std::size_t>(cam_thumb_w_) *
                   static_cast<std::size_t>(cam_thumb_h_) * 4ULL);
        convert_backbuffer_to_bgra32(
            static_cast<const std::uint8_t *>(mapped.pData),
            static_cast<int>(bb_desc.Width), static_cast<int>(bb_desc.Height),
            static_cast<int>(mapped.RowPitch), is_bgra, cam_thumb_w_,
            cam_thumb_h_, dst.data());
        if (r_idx == selected_rig_) {
          cam_thumb_uploaded_rig_ = -1;
        }
      }
      if (do_shot) {
        RgbaFrame shot;
        shot.width = static_cast<int>(bb_desc.Width);
        shot.height = static_cast<int>(bb_desc.Height);
        shot.pixels.resize(static_cast<std::size_t>(shot.width) *
                           static_cast<std::size_t>(shot.height) * 4ULL);
        const auto *src_base = static_cast<const std::uint8_t *>(mapped.pData);
        for (int y = 0; y < shot.height; ++y) {
          const std::uint8_t *srow =
              src_base + static_cast<std::size_t>(y) * mapped.RowPitch;
          std::uint8_t *drow =
              shot.pixels.data() +
              static_cast<std::size_t>(y) * static_cast<std::size_t>(shot.width) *
                  4ULL;
          if (is_bgra) {
            for (int x = 0; x < shot.width; ++x) {
              drow[x * 4 + 0] = srow[x * 4 + 2];
              drow[x * 4 + 1] = srow[x * 4 + 1];
              drow[x * 4 + 2] = srow[x * 4 + 0];
              drow[x * 4 + 3] = 255U;
            }
          } else {
            for (int x = 0; x < shot.width; ++x) {
              drow[x * 4 + 0] = srow[x * 4 + 0];
              drow[x * 4 + 1] = srow[x * 4 + 1];
              drow[x * 4 + 2] = srow[x * 4 + 2];
              drow[x * 4 + 3] = 255U;
            }
          }
        }
        std::lock_guard<std::mutex> lock(bg_mutex_);
        if (bg_started_ && !bg_stop_) {
          bg_screenshot_queue_.push_back(
              ScreenshotJob{std::move(shot), resolved_screenshots_dir()});
          bg_cv_.notify_one();
        }
      }
      context->Unmap(cam_thumb_staging_, 0);
    }
  } catch (...) {
  }
}

void DirectorUI::upload_cam_thumb_texture(ID3D11Device *device,
                                          ID3D11DeviceContext *context) noexcept {
  if (device == nullptr || context == nullptr || selected_rig_ < 0 ||
      selected_rig_ >= static_cast<int>(kMaxProfileRigs)) {
    return;
  }
  const auto &buf = cam_thumb_rgba_[static_cast<std::size_t>(selected_rig_)];
  const std::size_t expected = static_cast<std::size_t>(cam_thumb_w_) *
                               static_cast<std::size_t>(cam_thumb_h_) * 4ULL;
  if (buf.size() != expected || cam_thumb_uploaded_rig_ == selected_rig_) {
    return;
  }
  try {
    if (cam_thumb_tex_ == nullptr) {
      D3D11_TEXTURE2D_DESC td{};
      td.Width = static_cast<UINT>(cam_thumb_w_);
      td.Height = static_cast<UINT>(cam_thumb_h_);
      td.MipLevels = 1;
      td.ArraySize = 1;
      td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      td.SampleDesc.Count = 1;
      td.Usage = D3D11_USAGE_DYNAMIC;
      td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      if (FAILED(device->CreateTexture2D(&td, nullptr, &cam_thumb_tex_)) ||
          cam_thumb_tex_ == nullptr) {
        return;
      }
      if (FAILED(device->CreateShaderResourceView(cam_thumb_tex_, nullptr,
                                                &cam_thumb_srv_)) ||
          cam_thumb_srv_ == nullptr) {
        cam_thumb_tex_->Release();
        cam_thumb_tex_ = nullptr;
        return;
      }
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(cam_thumb_tex_, 0, D3D11_MAP_WRITE_DISCARD, 0,
                               &mapped)) &&
        mapped.pData != nullptr) {
      const std::size_t row_bytes =
          static_cast<std::size_t>(cam_thumb_w_) * 4ULL;
      for (int y = 0; y < cam_thumb_h_; ++y) {
        std::memcpy(static_cast<std::uint8_t *>(mapped.pData) +
                        static_cast<std::size_t>(y) * mapped.RowPitch,
                    buf.data() + static_cast<std::size_t>(y) * row_bytes,
                    row_bytes);
      }
      context->Unmap(cam_thumb_tex_, 0);
      cam_thumb_uploaded_rig_ = selected_rig_;
    }
  } catch (...) {
  }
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
  capture_cam_thumb_from_backbuffer(device, context, swap_chain);
  if (capture_clock_.state() == CaptureState::recording && !recording_paused_) {
    video_recorder_.capture_dx11_backbuffer(device, context, swap_chain,
                                            capture_clock_.elapsed().count());
  }
}

void DirectorUI::upload_preview_texture(ID3D11Device *device,
                                        ID3D11DeviceContext *context) {
  if (op_state_.active) {
    upload_cam_thumb_texture(device, context);
  }
  if (!panel_open_ref_) {
    return;
  }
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
  release_cam_thumb_gpu();
}

void DirectorUI::release_idle_preview_gpu() noexcept {
  video_player_.release_dx11_resources();
  release_cam_thumb_gpu();
}

void DirectorUI::record_present_frame_ms(double ms) noexcept {
  resource_governor_.record_present_ms(ms);
}

void DirectorUI::configure_stress_telemetry(
    const std::filesystem::path &csv_path, std::string tier_tag) {
  stress_telemetry_path_ = csv_path;
  stress_tier_tag_ = tier_tag.empty() ? std::string{"tier0"} : std::move(tier_tag);
  stress_telemetry_header_written_ = false;
  stress_telemetry_start_ = std::chrono::steady_clock::now();
  if (!stress_telemetry_path_.empty()) {
    std::lock_guard<std::mutex> lock(bg_mutex_);
    bg_stress_csv_path_ = stress_telemetry_path_;
  }
}

void DirectorUI::update_resource_telemetry(std::uint64_t vram_usage_bytes,
                                           std::uint64_t vram_budget_bytes,
                                           std::uint64_t working_set_bytes,
                                           std::uint64_t task_duration_us) {
  const VideoRecorderStats rec_stats = video_recorder_.stats();

  ResourceSample sample;
  sample.vram_usage_bytes = vram_usage_bytes;
  sample.vram_budget_bytes = vram_budget_bytes;
  sample.present_frame_ms = resource_governor_.present_ema_ms();
  sample.working_set_bytes = working_set_bytes;
  sample.task_duration_us = task_duration_us;
  sample.encoder_queue_depth = rec_stats.queue_depth;
  sample.dropped_frames = rec_stats.frames_dropped;
  sample.wasapi_underruns = 0ULL;
  sample.hardware_h264_active =
      (capture_clock_.state() == CaptureState::recording)
          ? rec_stats.hardware_h264_active
          : true;

  const ResourcePressure prev_pressure = governor_policy_.pressure;
  governor_policy_ = resource_governor_.evaluate(sample);
  last_resource_sample_ = sample;

  video_recorder_.set_desired_staging_slots(
      governor_policy_.target_staging_slots);
  video_player_.set_max_preview_size(governor_policy_.preview_max_width,
                                     governor_policy_.preview_max_height);
  video_exporter_.set_yield_ms(governor_policy_.exporter_yield_ms);

  if (governor_policy_.pressure != prev_pressure) {
    spdlog::info(
        "[ResourceGovernor] Pressure transition {} -> {} (VRAM {:.0f}/{:.0f} "
        "MiB = {:.1f}%, Present p99={:.2f}ms, Staging={} slots, Preview={}x{}, "
        "ExportYield={}ms).",
        ResourceGovernor::pressure_label(prev_pressure),
        ResourceGovernor::pressure_label(governor_policy_.pressure),
        static_cast<double>(sample.vram_usage_bytes) / (1024.0 * 1024.0),
        static_cast<double>(sample.vram_budget_bytes) / (1024.0 * 1024.0),
        governor_policy_.vram_ratio * 100.0, governor_policy_.present_p99_ms,
        governor_policy_.target_staging_slots,
        governor_policy_.preview_max_width, governor_policy_.preview_max_height,
        governor_policy_.exporter_yield_ms);
  }

  if (!stress_telemetry_path_.empty()) {
    if (stress_telemetry_start_ == std::chrono::steady_clock::time_point{}) {
      stress_telemetry_start_ = std::chrono::steady_clock::now();
    }
    const double elapsed_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                      stress_telemetry_start_)
            .count();
    std::lock_guard<std::mutex> lock(bg_mutex_);
    if (!bg_stop_ && bg_stress_csv_lines_.size() < 256U) {
      if (!stress_telemetry_header_written_) {
        bg_stress_csv_lines_.push_back(
            ResourceGovernor::format_telemetry_csv_header());
        stress_telemetry_header_written_ = true;
      }
      bg_stress_csv_lines_.push_back(ResourceGovernor::format_telemetry_csv_row(
          elapsed_s, stress_tier_tag_, sample, governor_policy_));
      bg_cv_.notify_one();
    }
  }
}

void DirectorUI::scan_takes_directory() {
  takes_.clear();
  ++takes_gen_;
  next_take_number_ = 1;
  {
    std::lock_guard<std::mutex> lock(bg_mutex_);
    bg_waveform_queue_.clear();
    bg_waveform_results_.clear();
  }

  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  if (!std::filesystem::is_directory(takes_dir, ec) || ec) {
    return;
  }

  // Single-pass directory enumeration (avoids O(N^2) nested scans).
  std::vector<std::filesystem::path> manifest_paths;
  std::vector<std::filesystem::path> mp4_paths;
  std::unordered_map<std::string, std::vector<std::pair<std::string, std::filesystem::path>>>
      sibling_angles;

  for (const auto &entry : std::filesystem::directory_iterator(takes_dir, ec)) {
    if (ec) {
      break;
    }
    if (is_reparse_point(entry.path()) || !entry.is_regular_file(ec) || ec) {
      continue;
    }
    const std::string fname = path_to_utf8(entry.path().filename());
    static constexpr std::string_view kManifestSuffix = ".sctake.json";
    if (fname.size() > kManifestSuffix.size() &&
        fname.compare(fname.size() - kManifestSuffix.size(),
                      kManifestSuffix.size(), kManifestSuffix) == 0) {
      manifest_paths.push_back(entry.path());
      continue;
    }
    if (to_lower_copy(entry.path().extension().string()) == ".mp4") {
      mp4_paths.push_back(entry.path());
      const std::string stem = path_to_utf8(entry.path().stem());
      const std::size_t sep = stem.find("__");
      if (sep != std::string::npos && sep > 0 && sep + 2 < stem.size()) {
        const std::string parent_id = stem.substr(0, sep);
        const std::string cam_id = stem.substr(sep + 2);
        if (is_valid_identifier(parent_id) && is_valid_identifier(cam_id)) {
          sibling_angles[parent_id].emplace_back(cam_id, entry.path());
        }
      }
    }
  }

  std::vector<std::string> seen_ids;
  auto has_seen = [&](std::string_view id) {
    return std::find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end();
  };

  for (const auto &mpath : manifest_paths) {
    try {
      nlohmann::json doc;
      if (!parse_bounded_json_file(mpath, 1U * 1024U * 1024U, 16, doc)) {
        continue;
      }
      const std::string fname = path_to_utf8(mpath.filename());
      static constexpr std::string_view kSuffix = ".sctake.json";
      std::string fallback_id = fname.substr(0, fname.size() - kSuffix.size());
      std::string rec_id = doc.value("id", fallback_id);
      if (!is_valid_identifier(rec_id)) {
        if (!is_valid_identifier(fallback_id)) {
          continue;
        }
        rec_id = fallback_id;
      }
      if (has_seen(rec_id)) {
        continue;
      }

      TakeRecord rec;
      rec.id = rec_id;
      rec.label = strip_control_chars(doc.value("label", ""));
      rec.profile_name = strip_control_chars(doc.value("profile", "Dialogue coverage"));
      rec.profile_id = doc.value("profile_id", "");
      rec.primary_camera_id = doc.value("primary_camera_id", "wide");
      if (!is_valid_identifier(rec.primary_camera_id)) {
        rec.primary_camera_id = "wide";
      }
      rec.mode = doc.value("mode", "timed");
      rec.status = strip_control_chars(doc.value("status", "COMPLETE"));
      rec.created_utc = doc.value("created_utc", "");
      const double raw_dur = doc.value("duration_seconds", 0.0);
      rec.duration_seconds =
          std::isfinite(raw_dur) ? std::clamp(raw_dur, 0.0, 86400.0) : 0.0;
      rec.byte_size = doc.value(
          "byte_size",
          static_cast<std::uint64_t>(std::filesystem::file_size(mpath, ec)));
      rec.manifest_path = mpath;

      if (doc.contains("angle_mp4s") && doc["angle_mp4s"].is_object()) {
        for (const auto &[cam_id, rel_val] : doc["angle_mp4s"].items()) {
          if (!is_valid_identifier(cam_id) || !rel_val.is_string()) {
            continue;
          }
          const std::string rel_name = rel_val.get<std::string>();
          if (!is_safe_child_filename(rel_name) ||
              to_lower_copy(utf8_to_path(rel_name).extension().string()) != ".mp4") {
            continue;
          }
          const auto ang_path = takes_dir / utf8_to_path(rel_name);
          if (is_contained_path(takes_dir, ang_path, true, false)) {
            rec.angle_mp4s.emplace(cam_id, ang_path);
          }
        }
      }

      const std::filesystem::path candidate_replay =
          takes_dir / utf8_to_path(rec.id + ".screplay");
      if (is_contained_path(takes_dir, candidate_replay, true, false)) {
        rec.replay_path = candidate_replay;
        ReplayFileHeader rhdr;
        if (probe_screplay_header(candidate_replay, rhdr) ==
            ReplayReadStatus::ok) {
          rec.has_screplay_v2 = true;
          rec.replay_frame_count = rhdr.frame_count;
          if (rec.profile_id.empty()) {
            rec.profile_id = rhdr.profile_id;
          }
          if (!rhdr.primary_camera_id.empty() &&
              is_valid_identifier(rhdr.primary_camera_id)) {
            rec.primary_camera_id = rhdr.primary_camera_id;
          }
        }
      }

      const std::string mp4_name = doc.value("mp4_file", rec.id + ".mp4");
      if (is_safe_child_filename(mp4_name) &&
          to_lower_copy(utf8_to_path(mp4_name).extension().string()) == ".mp4") {
        const std::filesystem::path candidate_mp4 =
            takes_dir / utf8_to_path(mp4_name);
        if (is_contained_path(takes_dir, candidate_mp4, true, false)) {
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
              enqueue_waveform_extraction(rec.id, candidate_mp4);
            }
            if (!rec.primary_camera_id.empty()) {
              rec.angle_mp4s.try_emplace(rec.primary_camera_id, candidate_mp4);
            }
          }
        }
      }

      if (const auto sit = sibling_angles.find(rec.id);
          sit != sibling_angles.end()) {
        for (const auto &[cam_id, ang_path] : sit->second) {
          rec.angle_mp4s.try_emplace(cam_id, ang_path);
        }
      }

      int parsed_num = 0;
      if (try_parse_take_number(rec.id, parsed_num) &&
          parsed_num >= next_take_number_ &&
          parsed_num < std::numeric_limits<int>::max()) {
        next_take_number_ = parsed_num + 1;
      }
      seen_ids.push_back(rec.id);
      takes_.push_back(std::move(rec));
    } catch (const std::exception &) {
    }
  }

  // Also discover standalone `.mp4` files dropped directly into TakesFolder.
  for (const auto &mp4_path : mp4_paths) {
    const std::string stem = path_to_utf8(mp4_path.stem());
    if (stem.find("__") != std::string::npos) {
      continue;
    }
    if (!is_valid_identifier(stem) || has_seen(stem)) {
      continue;
    }
    const Mp4Metadata meta = probe_mp4_metadata(mp4_path);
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
    rec.mp4_path = mp4_path;
    rec.video_width = meta.width;
    rec.video_height = meta.height;
    rec.video_fps = meta.fps;
    rec.has_video = true;
    rec.has_audio = meta.has_audio;
    if (rec.has_audio) {
      enqueue_waveform_extraction(rec.id, mp4_path);
    }
    seen_ids.push_back(rec.id);
    takes_.push_back(std::move(rec));
  }

  // Also discover clean PNG screenshots in ScreenshotsFolder (`screencapture-000.png`, etc.).
  const auto shots_dir = resolved_screenshots_dir();
  std::error_code sec;
  if (std::filesystem::is_directory(shots_dir, sec) && !sec &&
      !is_reparse_point(shots_dir)) {
    for (const auto &entry :
         std::filesystem::directory_iterator(shots_dir, sec)) {
      if (sec) {
        break;
      }
      if (is_reparse_point(entry.path()) || !entry.is_regular_file(sec) ||
          sec) {
        continue;
      }
      if (to_lower_copy(entry.path().extension().string()) != ".png") {
        continue;
      }
      const std::string stem = path_to_utf8(entry.path().stem());
      if (!is_valid_identifier(stem) || has_seen(stem)) {
        continue;
      }
      if (!is_contained_path(shots_dir, entry.path(), true, false)) {
        continue;
      }
      const PngMetadata pmeta = probe_png_metadata(entry.path());
      if (!pmeta.valid) {
        continue;
      }
      TakeRecord rec;
      rec.id = stem;
      rec.label = "Screenshot";
      rec.profile_name = "Still Frame";
      rec.mode = "still";
      rec.status = "IMG";
      rec.duration_seconds = 4.0;
      rec.byte_size = pmeta.byte_size;
      rec.mp4_path = entry.path();
      rec.video_width = pmeta.width;
      rec.video_height = pmeta.height;
      rec.video_fps = 30.0;
      rec.has_video = true;
      rec.has_audio = false;
      rec.is_still_image = true;
      seen_ids.push_back(rec.id);
      takes_.push_back(std::move(rec));
    }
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

  const CameraProfile *prof_ptr = active_profile();
  if (prof_ptr == nullptr) {
    std::string msg = "Cannot start recording: no camera profiles loaded.";
    status_banner_ = msg;
    if (out_message) {
      *out_message = std::move(msg);
    }
    return false;
  }

  const auto &current_profile = *prof_ptr;
  const auto takes_dir = resolved_takes_dir();
  std::error_code ec;
  std::filesystem::create_directories(takes_dir, ec);
  preflight_conditions_.storage_writable = !ec;
  preflight_conditions_.operation_in_progress = false;
  preflight_conditions_.storage_budget_available =
      (storage_status_.health != StorageHealth::full);

  const auto report =
      run_preflight(preflight_profile_snapshot(current_profile),
                    preflight_conditions_);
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
  pending_replay_discontinuity_ = false;
  reshoot_angle_active_ = false;
  reshoot_replay_actors_ = false;
  reshoot_master_take_id_.clear();
  reshoot_target_camera_id_.clear();
  reshoot_target_duration_sec_ = 0.0;
  ++capture_session_gen_;
  active_take_id_ = format_take_id(next_take_number_++);
  active_take_label_ = strip_control_chars(
      label.empty() ? std::string_view{take_label_buf_} : label);
  active_take_mp4_ = takes_dir / (active_take_id_ + ".mp4");
  invalidate_bg_waveform(active_take_mp4_);
  video_player_.invalidate_file(active_take_mp4_);
  audio_playback_.invalidate_file(active_take_mp4_);
  active_take_bytes_ = 2048ULL;
  active_take_partial_sec_ = 0.0;
  preflight_conditions_.operation_in_progress = true;

  if (dev_scenario_armed_ && !profiles_.empty()) {
    const int p_idx = std::clamp(
        selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
    const auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
    const std::size_t count =
        std::min<std::size_t>(rigs.size(), dev_rec_baselines_.size());
    for (std::size_t i = 0; i < count; ++i) {
      dev_rec_baselines_[i] = rigs[i];
    }
    dev_rec_has_baselines_ = (count > 0);
  }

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
  if (!recording_paused_) {
    pending_replay_discontinuity_ = true;
  }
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
  const CameraProfile *prof_ptr = active_profile();
  const std::string profile_name =
      prof_ptr != nullptr ? prof_ptr->name : std::string{"Unknown"};
  const std::string profile_id =
      prof_ptr != nullptr ? prof_ptr->id : std::string{};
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
      ++takes_gen_;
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
  bool has_replay_v2 = false;
  bool write_ok = true;

  try {
    std::string replay_err;
    if (replay_session_.stop_and_write(replay_path, &replay_frame_count,
                                       &replay_err)) {
      has_replay_v2 = true;
    } else {
      spdlog::warn("Replay v2 write failed for {}: {} (saving MP4 manifest anyway)",
                   active_take_id_, replay_err);
      replay_frame_count = 0;
    }

    std::uint64_t replay_size = 0;
    if (has_replay_v2 && std::filesystem::exists(replay_path, ec)) {
      replay_size = static_cast<std::uint64_t>(
          std::filesystem::file_size(replay_path, ec));
    }

    nlohmann::json angle_obj = nlohmann::json::object();
    if (!active_take_mp4_.empty() && !primary_cam_id.empty()) {
      angle_obj[primary_cam_id] = path_to_utf8(active_take_mp4_.filename());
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
        {"mp4_file", path_to_utf8(active_take_mp4_.filename())},
        {"video_width", mp4_meta.width},
        {"video_height", mp4_meta.height},
        {"video_fps", mp4_meta.fps},
        {"has_audio", mp4_meta.has_audio},
        {"replay_frame_count", replay_frame_count},
        {"angle_mp4s", angle_obj},
        {"byte_size", replay_size + mp4_bytes},
    };
    const std::string serialized = doc.dump(2) + "\n";
    if (!atomic_write_text_file(manifest_path, serialized)) {
      write_ok = false;
    } else {
      total_written_bytes = replay_size + mp4_bytes +
                            static_cast<std::uint64_t>(serialized.size());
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
    rec.replay_path = has_replay_v2 ? replay_path : std::filesystem::path{};
    rec.has_screplay_v2 = has_replay_v2;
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
      enqueue_waveform_extraction(rec.id, active_take_mp4_);
    }
    takes_.push_back(std::move(rec));
    ++takes_gen_;
    select_source_take(static_cast<int>(takes_.size()) - 1);

    if (dev_rec_has_baselines_ && !profiles_.empty()) {
      const int p_idx = std::clamp(
          selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
      auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
      const std::size_t count =
          std::min<std::size_t>(rigs.size(), dev_rec_baselines_.size());
      for (std::size_t i = 0; i < count; ++i) {
        rigs[i] = dev_rec_baselines_[i];
      }
      if (selected_rig_ >= 0 && selected_rig_ < static_cast<int>(rigs.size())) {
        op_state_.dutch_roll_deg = std::clamp(
            rigs[static_cast<std::size_t>(selected_rig_)].rotation_degrees.y,
            -45.0F, 45.0F);
      }
      dev_rec_has_baselines_ = false;
    }

    if (dev_scenario_armed_ && !reshoot_angle_active_ &&
        dev_scenario_.auto_queue_take_to_timeline && !takes_.empty()) {
      sequence_ = EditSequence{};
      selected_clip_ = -1;
      sync_sequence_transport();
      insert_take_at(static_cast<int>(takes_.size()) - 1, 0U, true);
      preview_sequence_mode_ = true;
    } else if (!reshoot_angle_active_ && !interrupted_full && !takes_.empty()) {
      if (settings_.workflow_config.auto_queue_recorded_take) {
        insert_take_at(static_cast<int>(takes_.size()) - 1,
                       sequence_.clips().size(), true);
      }
      if (settings_.workflow_config.auto_open_edit_after_rec) {
        pending_tab_select_ = 1;
      }
    }
  } else {
    dev_rec_has_baselines_ = false;
    capture_clock_.fail_finalization();
    capture_clock_.reset_after_failure();
  }

  live_camera_preview_ = false;
  if (dev_scenario_armed_ && op_state_.active) {
    exit_operator_mode();
  }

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
  if (dev_scenario_armed_ && write_ok && !interrupted_full &&
      !reshoot_angle_active_ && dev_scenario_.auto_queue_take_to_timeline) {
    show_hud_toast(
        msg + " -> Queued on Timeline! Press Shift+F8 -> Edit/Export.", 6.0);
  } else {
    show_hud_toast(interrupted_full ? "STORAGE FULL! Partial take saved." : msg,
                   interrupted_full ? 6.0 : 3.5);
  }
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
    nlohmann::json doc = nlohmann::json::object();
    std::error_code ec;
    if (std::filesystem::exists(manifest_path, ec) && !ec) {
      nlohmann::json parsed;
      if (parse_bounded_json_file(manifest_path, 1U * 1024U * 1024U, 16, parsed)) {
        doc = std::move(parsed);
      }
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
      doc["mp4_file"] = path_to_utf8(target.mp4_path.filename());
    }
    doc["video_width"] = target.video_width;
    doc["video_height"] = target.video_height;
    doc["video_fps"] = target.video_fps;
    doc["has_audio"] = target.has_audio;
    doc["replay_frame_count"] = target.replay_frame_count;
    nlohmann::json angle_obj = nlohmann::json::object();
    for (const auto &[cid, apath] : target.angle_mp4s) {
      if (is_valid_identifier(cid) && !apath.empty()) {
        angle_obj[cid] = path_to_utf8(apath.filename());
      }
    }
    doc["angle_mp4s"] = angle_obj;

    const std::string serialized = doc.dump(2) + "\n";
    if (!atomic_write_text_file(manifest_path, serialized)) {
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
      !is_valid_identifier(camera_id) || mp4_path.empty()) {
    return;
  }
  const auto takes_dir = resolved_takes_dir();
  if (!is_contained_path(takes_dir, mp4_path, true, false)) {
    status_banner_ = "Cannot link angle outside Takes folder.";
    return;
  }
  auto &master = takes_[static_cast<std::size_t>(master_take_index)];
  master.angle_mp4s[std::string{camera_id}] = mp4_path;
  ++takes_gen_;
  (void)persist_take_manifest(master_take_index);
  status_banner_ = "Linked camera '" + std::string{camera_id} + "' to '" +
                   path_to_utf8(mp4_path.filename()) + "'.";
}

bool DirectorUI::start_angle_pass_recording(std::string_view master_take_id,
                                            std::string_view camera_id,
                                            bool replay_actors) {
  refresh_storage_status();
  if (capture_clock_.state() == CaptureState::recording) {
    status_banner_ = "Finish or stop the current recording first.";
    return false;
  }
  if (!is_valid_identifier(master_take_id) || !is_valid_identifier(camera_id)) {
    status_banner_ = "Invalid take or camera identifier for 3D pass.";
    return false;
  }
  const CameraProfile *prof_ptr = active_profile();
  if (storage_status_.health == StorageHealth::full || prof_ptr == nullptr) {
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

  const auto &current_profile = *prof_ptr;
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
  const auto report =
      run_preflight(preflight_profile_snapshot(current_profile),
                    preflight_conditions_);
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
  invalidate_bg_waveform(active_take_mp4_);
  video_player_.invalidate_file(active_take_mp4_);
  audio_playback_.invalidate_file(active_take_mp4_);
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
    reshoot_replay_actors_ = false;
    reshoot_master_take_id_.clear();
    reshoot_target_camera_id_.clear();
    reshoot_target_duration_sec_ = 0.0;
    active_take_id_.clear();
    active_take_label_.clear();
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
  if (!is_safe_local_shell_path(takes_dir)) {
    status_banner_ = "Refused unsafe Takes folder path.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(takes_dir, ec);
  if (ec || is_reparse_point(takes_dir)) {
    status_banner_ = "Refused reparse/invalid Takes folder path.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  const HINSTANCE rc = ShellExecuteW(nullptr, L"explore", takes_dir.c_str(),
                                     nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(rc) <= 32) {
    status_banner_ = "Failed to open Takes folder.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  status_banner_ = "Opened Takes folder: " + path_to_utf8(takes_dir);
}

void DirectorUI::open_screenshots_folder() {
  const auto shots_dir = resolved_screenshots_dir();
  if (!is_safe_local_shell_path(shots_dir)) {
    status_banner_ = "Refused unsafe Screenshots folder path.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(shots_dir, ec);
  if (ec || is_reparse_point(shots_dir)) {
    status_banner_ = "Refused reparse/invalid Screenshots folder path.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  const HINSTANCE rc = ShellExecuteW(nullptr, L"explore", shots_dir.c_str(),
                                     nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(rc) <= 32) {
    status_banner_ = "Failed to open Screenshots folder.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  status_banner_ = "Opened Screenshots folder: " + path_to_utf8(shots_dir);
}

void DirectorUI::request_screenshot_capture() noexcept {
  pending_screenshot_capture_ = true;
}

void DirectorUI::add_camera_rig() {
  if (profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rigs.size() >= kMaxProfileRigs) {
    status_banner_ = "Maximum of 4 cameras per setup reached.";
    return;
  }
  const std::size_t next_num = rigs.size() + 1U;
  std::string cand_id = "camera-" + std::to_string(next_num);
  auto exists_id = [&](std::string_view id) {
    for (const auto &r : rigs) {
      if (r.id == id) {
        return true;
      }
    }
    return false;
  };
  int extra = static_cast<int>(next_num);
  while (exists_id(cand_id) && extra < 20) {
    cand_id = "camera-" + std::to_string(++extra);
  }
  CameraRig added;
  if (!rigs.empty()) {
    const int cur_idx = std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
    added = rigs[static_cast<std::size_t>(cur_idx)];
    added.offset.x += 90.0F;
  } else {
    added.anchor = "player";
    added.offset = Vector3{0.0F, -220.0F, 145.0F};
    added.fov_degrees = 55.0F;
    added.motion = "follow";
  }
  added.id = std::move(cand_id);
  added.role = "Camera " + std::to_string(extra);
  const int new_idx = static_cast<int>(rigs.size());
  rigs.push_back(std::move(added));
  if (new_idx >= 0 && new_idx < static_cast<int>(kMaxProfileRigs)) {
    op_state_.slot_locks[static_cast<std::size_t>(new_idx)] = CameraSlotLockState{};
  }
  selected_rig_ = new_idx;
  status_banner_ = "Added [" + std::to_string(new_idx + 1) + "] " +
                   rigs[static_cast<std::size_t>(new_idx)].role + " (" +
                   std::to_string(rigs.size()) + "/4 cameras).";
}

void DirectorUI::capture_nle_monitor_screenshot() {
  RgbaFrame frame;
  if (!video_player_.copy_current_frame(frame) || !frame.valid()) {
    status_banner_ =
        "No active decoded video/still frame in the NLE Video Monitor yet.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  std::lock_guard<std::mutex> lock(bg_mutex_);
  if (!bg_started_ || bg_stop_) {
    return;
  }
  bg_screenshot_queue_.push_back(
      ScreenshotJob{std::move(frame), resolved_screenshots_dir()});
  bg_cv_.notify_one();
}

void DirectorUI::remove_active_camera_rig() {
  if (profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rigs.size() <= 1U) {
    status_banner_ = "At least 1 camera is required in a setup.";
    return;
  }
  const int r_idx =
      std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
  const std::string removed_id = rigs[static_cast<std::size_t>(r_idx)].id;
  rigs.erase(rigs.begin() + r_idx);
  for (std::size_t i = static_cast<std::size_t>(r_idx); i + 1U < kMaxProfileRigs;
       ++i) {
    op_state_.slot_locks[i] = op_state_.slot_locks[i + 1U];
  }
  op_state_.slot_locks[kMaxProfileRigs - 1U] = CameraSlotLockState{};
  selected_rig_ = std::clamp(r_idx, 0, static_cast<int>(rigs.size()) - 1);
  status_banner_ = "Removed camera '" + removed_id + "' (" +
                   std::to_string(rigs.size()) + "/4 cameras remaining).";
}

void DirectorUI::toggle_selected_rig_lock() {
  if (profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  const auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rigs.empty()) {
    return;
  }
  const int r_idx =
      std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
  auto &lk = op_state_.slot_locks[static_cast<std::size_t>(r_idx)];
  lk.locked = !lk.locked;
  if (lk.locked &&
      static_cast<std::size_t>(r_idx) < live_telemetry_.rig_pose_count) {
    const auto &pose = live_telemetry_.all_rig_poses[static_cast<std::size_t>(r_idx)];
    lk.locked_world_pos = pose.position;
    lk.locked_pitch_rad = pose.pitch_rad;
    lk.locked_yaw_rad = pose.yaw_rad;
  }
  const std::string &cid = rigs[static_cast<std::size_t>(r_idx)].id;
  status_banner_ = lk.locked
                       ? ("Locked off [" + std::to_string(r_idx + 1) + "] " +
                          cid +
                          (lk.world_lock ? " (Tripod World Lock)."
                                         : " (Follow Lock)."))
                       : ("Unlocked [" + std::to_string(r_idx + 1) + "] " +
                          cid + " for repositioning.");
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
    invalidate_bg_waveform(target.mp4_path);
  }
  for (const auto &[cam_id, ang_path] : target.angle_mp4s) {
    (void)cam_id;
    if (!ang_path.empty() && ang_path != target.mp4_path) {
      video_player_.invalidate_file(ang_path);
      audio_playback_.invalidate_file(ang_path);
      invalidate_bg_waveform(ang_path);
    }
  }

  const auto takes_dir = resolved_takes_dir();
  const auto shots_dir = resolved_screenshots_dir();
  const auto &allowed_root = target.is_still_image ? shots_dir : takes_dir;
  std::vector<std::string> remove_errors;
  auto try_remove_file = [&](const std::filesystem::path &path) {
    if (path.empty()) {
      return;
    }
    if (!is_contained_path(allowed_root, path, true, false)) {
      remove_errors.push_back(path.filename().string() + " (outside folder)");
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
  typing_poll_accum_ += clamped_dt;
  if ((live_camera_preview_ || op_state_.active) &&
      capture_clock_.state() != CaptureState::recording) {
    live_cam_elapsed_sec_ += clamped_dt;
  }
  if (hud_toast_timer_ > 0.0) {
    hud_toast_timer_ = std::max(0.0, hud_toast_timer_ - clamped_dt);
  }

  drain_bg_results();
  drain_picker_result();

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

    if (dev_scenario_armed_ && !reshoot_angle_active_ &&
        !dev_scenario_.keyframes.empty() && !profiles_.empty()) {
      const int p_idx = std::clamp(
          selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
      auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
      if (!rigs.empty()) {
        const double rec_sec =
            static_cast<double>(capture_clock_.elapsed().count()) / 1'000'000.0;
        int cur_idx = std::clamp(selected_rig_, 0,
                                 static_cast<int>(rigs.size()) - 1);
        int next_idx = cur_idx;
        const CameraRig &base0 =
            dev_rec_has_baselines_
                ? dev_rec_baselines_[static_cast<std::size_t>(cur_idx)]
                : rigs[static_cast<std::size_t>(cur_idx)];
        CameraRig scratch = rigs[static_cast<std::size_t>(cur_idx)];
        std::string pov_snap;
        bool fast_damp = false;
        evaluate_dev_scenario_at(dev_scenario_, rec_sec, base0, scratch,
                                 op_state_.lens, next_idx, &pov_snap,
                                 &fast_damp);
        next_idx = std::clamp(next_idx, 0, static_cast<int>(rigs.size()) - 1);
        if (next_idx != cur_idx) {
          selected_rig_ = next_idx;
          rig_label_synced_rig_ = -1;
          cur_idx = next_idx;
        }
        const CameraRig &active_base =
            dev_rec_has_baselines_
                ? dev_rec_baselines_[static_cast<std::size_t>(cur_idx)]
                : rigs[static_cast<std::size_t>(cur_idx)];
        evaluate_dev_scenario_at(dev_scenario_, rec_sec, active_base,
                                 rigs[static_cast<std::size_t>(cur_idx)],
                                 op_state_.lens, next_idx, &pov_snap,
                                 &fast_damp);
        if (std::abs(rigs[static_cast<std::size_t>(cur_idx)].rotation_degrees.y) >
                0.05F ||
            std::abs(dev_scenario_.initial_roll_deg) > 0.05F) {
          op_state_.dutch_roll_deg = std::clamp(
              rigs[static_cast<std::size_t>(cur_idx)].rotation_degrees.y,
              -45.0F, 45.0F);
        }
        dev_fast_damping_ = fast_damp;
        if (!pov_snap.empty() && pov_snap != last_dev_pov_snap_) {
          last_dev_pov_snap_ = pov_snap;
          if (pov_snap == "first_person") {
            pending_one_shot_pov_cmd_ = 1;
          } else if (pov_snap == "third_person") {
            pending_one_shot_pov_cmd_ = 2;
          }
        }
      }
    }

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
    {
      std::lock_guard<std::mutex> lock(bg_mutex_);
      if (bg_started_ && !bg_stop_) {
        bg_storage_takes_dir_ = resolved_takes_dir();
        bg_max_storage_gb_ = settings_.storage_config.max_storage_gb;
        bg_min_free_gb_ = settings_.storage_config.min_free_disk_gb;
        bg_storage_req_ = true;
        bg_cv_.notify_one();
      }
    }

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

  const CameraProfile *prof = active_profile();
  const bool dev_live_cam_driving =
      dev_scenario_armed_ && !reshoot_angle_active_ &&
      (capture_clock_.state() == CaptureState::recording) &&
      !recording_paused_ &&
      (dev_scenario_.walkable_follow || dev_scenario_.player_pov_free ||
       dev_scenario_.live_camera_preview || !dev_scenario_.keyframes.empty());
  const bool pov_free_needs_optics =
      (op_state_.camera_mode == PlayableCameraMode::player_pov_free) &&
      (capture_clock_.state() == CaptureState::recording ||
       op_state_.lens.enabled || op_state_.pov_override_fov ||
       std::abs(op_state_.dutch_roll_deg) > 0.05F ||
       pending_one_shot_pov_cmd_ != 0);
  const bool want_live_cam =
      live_camera_preview_ || op_state_.active || dev_live_cam_driving ||
      pov_free_needs_optics ||
      (capture_clock_.state() == CaptureState::recording &&
       reshoot_angle_active_ && !recording_paused_);
  int target_rig_idx = selected_rig_;
  if (want_live_cam && prof != nullptr && !prof->rigs.empty()) {
    const std::string target_cam =
        (reshoot_angle_active_ && !reshoot_target_camera_id_.empty())
            ? reshoot_target_camera_id_
            : active_monitor_camera_id();
    for (int r = 0; r < static_cast<int>(prof->rigs.size()); ++r) {
      if (prof->rigs[static_cast<std::size_t>(r)].id == target_cam) {
        target_rig_idx = r;
        break;
      }
    }
    target_rig_idx = std::clamp(
        target_rig_idx, 0, static_cast<int>(prof->rigs.size()) - 1);
  }

  const SceneFrame *replay_frame_ptr = nullptr;
  SceneFrame sampled_frame{};
  bool apply_replay_actors = false;
  Vector3 scene_origin{};

  if (reshoot_angle_active_ && reshoot_replay_actors_ && !recording_paused_ &&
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

  bool poll_typing = false;
  if (typing_poll_accum_ >= 0.10) {
    typing_poll_accum_ = 0.0;
    poll_typing = true;
  }

  const bool send_disc = capturing && pending_replay_discontinuity_;
  if (send_disc) {
    pending_replay_discontinuity_ = false;
  }

  const double rec_elapsed_sec =
      static_cast<double>(capture_clock_.elapsed().count()) / 1'000'000.0;
  const double elapsed_sec =
      (capture_clock_.state() == CaptureState::recording)
          ? rec_elapsed_sec
          : live_cam_elapsed_sec_;
  const bool want_hide_hud =
      op_state_.hide_game_hud_on_rec &&
      (capture_clock_.state() == CaptureState::recording) &&
      !recording_paused_ && !panel_open_ref_;
  const int one_shot_cmd = pending_one_shot_pov_cmd_;
  pending_one_shot_pov_cmd_ = 0;

  const std::vector<CameraRig> *rigs_ptr =
      (prof != nullptr) ? &prof->rigs : nullptr;
  bridge.schedule_game_thread_tick(
      capturing, capture_session_gen_, send_disc, capture_clock_.elapsed(),
      capturing ? &replay_session_ : nullptr, rigs_ptr, target_rig_idx,
      op_state_.slot_locks, want_live_cam, op_state_.active,
      op_state_.view_mode, op_state_.observer, op_state_.camera_mode,
      op_state_.sync_first_person_fov, op_state_.pov_override_fov,
      op_state_.dutch_roll_deg, dev_fast_damping_, one_shot_cmd, want_hide_hud,
      settings_.workflow_config.mute_game_music,
      settings_.workflow_config.mute_game_voice,
      op_state_.lens, !want_live_cam && !op_state_.active, replay_frame_ptr,
      apply_replay_actors, scene_origin, elapsed_sec, poll_typing);
  live_telemetry_ = bridge.latest_snapshot();
}

void DirectorUI::render_hud_strip() {
  const bool is_recording = (capture_clock_.state() == CaptureState::recording);
  const bool storage_alert =
      (storage_status_.health != StorageHealth::ok) || full_alert_latched_;
  const bool show_toast = (hud_toast_timer_ > 0.0 && !hud_toast_.empty());
  const bool input_lock_alert =
      live_telemetry_.controlmap_valid && !live_telemetry_.block_kbm_desired &&
      !live_telemetry_.menus_or_paused &&
      !live_telemetry_.engine_freecam_active &&
      (live_telemetry_.controlmap_ignore_kbm ||
       live_telemetry_.controlmap_missing_bits != 0U);

  if (!is_recording && !storage_alert && !show_toast && !op_state_.active &&
      !live_camera_preview_ && !input_lock_alert) {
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
    if (op_state_.active || live_camera_preview_) {
      ImGui::SameLine();
      ImGui::TextColored(
          ImVec4(0.45F, 0.90F, 1.0F, 1.0F),
          "[BLOCKING ACTIVE - Shift+F11:Exit | Ctrl+Shift+F12:Reset]");
    } else if (op_state_.camera_mode == PlayableCameraMode::player_pov_free) {
      ImGui::SameLine();
      ImGui::TextColored(
          ImVec4(0.55F, 0.92F, 0.65F, 1.0F), "[POV FREE: %s]",
          live_telemetry_.engine_first_person ? "1ST-P" : "3RD-P");
    }
    if (live_telemetry_.game_hud_hidden_by_cinema) {
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.75F, 0.80F, 0.92F, 1.0F), "[HUD HIDDEN]");
    }
  } else if (op_state_.active) {
    const CameraRig *rig = active_rig();
    const float eff_focus = op_state_.lens.auto_focus
                                ? live_telemetry_.active_subject_distance
                                : op_state_.lens.focus_distance;
    const float f_mm =
        rig != nullptr ? fov_deg_to_focal_length_mm(rig->fov_degrees) : 35.0F;
    const bool is_locked =
        (selected_rig_ >= 0 &&
         selected_rig_ < static_cast<int>(kMaxProfileRigs) &&
         op_state_.slot_locks[static_cast<std::size_t>(selected_rig_)].locked);
    ImGui::TextColored(is_locked ? ImVec4(0.96F, 0.78F, 0.28F, 1.0F)
                                 : ImVec4(0.55F, 0.86F, 1.0F, 1.0F),
                       "[BLOCKING %s%s]",
                       op_state_.view_mode == CameraViewMode::first_person
                           ? "1ST-P"
                           : "3RD-P",
                       is_locked ? " LOCKED" : "");
    ImGui::SameLine();
    ImGui::Text(
        "[%d] %s  |  %.0fmm %s  |  f/%.1f  |  Focus %.0fu (%s)  |  Wheel:%s  "
        "|  F:View L:Lock | Esc/Shift+F8:Panel | Shift+F11:Exit | "
        "Ctrl+Shift+F12:Reset",
        selected_rig_ + 1, rig != nullptr ? rig->role.c_str() : "Camera",
        static_cast<double>(f_mm), focal_length_class_label(f_mm),
        static_cast<double>(op_state_.lens.f_stop),
        static_cast<double>(eff_focus),
        op_state_.lens.auto_focus ? "AUTO" : "MAN",
        operator_wheel_mode_label(op_state_.wheel_mode));
  } else if (live_camera_preview_) {
    const CameraRig *rig = active_rig();
    ImGui::TextColored(ImVec4(0.55F, 0.86F, 1.0F, 1.0F), "[DIRECTOR BLOCKING]");
    ImGui::SameLine();
    ImGui::Text(
        "[%d] %s  |  Esc/Shift+F8:Fly Full-Screen  |  Ctrl+Shift+F12:Reset",
        selected_rig_ + 1,
        rig != nullptr ? rig->role.c_str() : "Camera");
  } else {
    ImGui::TextColored(ImVec4(0.75F, 0.85F, 0.96F, 1.0F), "[CINEMA]");
  }

  if (input_lock_alert) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0F, 0.30F, 0.30F, 1.0F),
                       "[INPUT LOCK DETECTED - Ctrl+Shift+F12:Reset]");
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

  if (governor_policy_.vram_ratio >= 0.92) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.98F, 0.72F, 0.22F, 1.0F), "[VRAM TIGHT]");
  } else if (governor_policy_.pressure == ResourcePressure::critical &&
             (is_recording || video_exporter_.progress().running)) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.98F, 0.72F, 0.22F, 1.0F), "[PERF YIELD]");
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

  std::memset(screenshots_folder_buf_, 0, sizeof(screenshots_folder_buf_));
  const auto shot_count =
      std::min<std::size_t>(settings_.storage_config.screenshots_folder.size(),
                            sizeof(screenshots_folder_buf_) - 1);
  std::memcpy(screenshots_folder_buf_,
              settings_.storage_config.screenshots_folder.data(), shot_count);

  auto copy_str_buf = [](char *dst, std::size_t cap, const std::string &src) {
    std::memset(dst, 0, cap);
    const auto n = std::min<std::size_t>(src.size(), cap - 1);
    std::memcpy(dst, src.data(), n);
  };

  std::filesystem::path proj =
      settings_.project_config.project_file.empty()
          ? (resolved_export_dir() / "SkyrimCinemaProject.scproj.json")
          : utf8_to_path(settings_.project_config.project_file);
  const std::string proj_utf8 = path_to_utf8(proj);
  copy_str_buf(project_path_buf_, sizeof(project_path_buf_), proj_utf8);
  copy_str_buf(project_name_buf_, sizeof(project_name_buf_),
               settings_.project_config.project_name);
  copy_str_buf(director_name_buf_, sizeof(director_name_buf_),
               settings_.project_config.director_name);
  copy_str_buf(scene_slate_buf_, sizeof(scene_slate_buf_),
               settings_.project_config.scene_slate);
  copy_str_buf(project_notes_buf_, sizeof(project_notes_buf_),
               settings_.project_config.notes);

  for (std::size_t si = 0; si < settings_.workspace_slots.size(); ++si) {
    copy_str_buf(workspace_slot_name_bufs_[si],
                 sizeof(workspace_slot_name_bufs_[si]),
                 settings_.workspace_slots[si].name);
  }

  std::string exp_name = settings_.export_config.output_filename;
  if (exp_name.empty()) {
    exp_name = build_project_export_filename(settings_.project_config,
                                             settings_.export_config.format);
    if (settings_.export_config.auto_sync_from_project) {
      settings_.export_config.output_filename = exp_name;
    }
  }
  copy_str_buf(export_filename_buf_, sizeof(export_filename_buf_), exp_name);

  std::memset(title_overlay_buf_, 0, sizeof(title_overlay_buf_));
  const auto t_count =
      std::min<std::size_t>(settings_.export_config.title_text.size(),
                            sizeof(title_overlay_buf_) - 1);
  std::memcpy(title_overlay_buf_, settings_.export_config.title_text.data(),
              t_count);

  std::memset(title_subtitle_buf_, 0, sizeof(title_subtitle_buf_));
  const auto ts_count =
      std::min<std::size_t>(settings_.export_config.title_subtitle.size(),
                            sizeof(title_subtitle_buf_) - 1);
  std::memcpy(title_subtitle_buf_,
              settings_.export_config.title_subtitle.data(), ts_count);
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
      if (is_reparse_point(entry.path())) {
        continue;
      }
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
  if (!is_safe_local_shell_path(exp_dir)) {
    status_banner_ = "Refused unsafe Exports folder path.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(exp_dir, ec);
  if (ec || is_reparse_point(exp_dir)) {
    status_banner_ = "Refused reparse/invalid Exports folder path.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
  const HINSTANCE rc = ShellExecuteW(nullptr, L"explore", exp_dir.c_str(),
                                     nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(rc) <= 32) {
    status_banner_ = "Failed to open Exports folder.";
    show_hud_toast(status_banner_, 3.0);
    return;
  }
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
  if (!is_contained_path(resolved_export_dir(), target.path,
                         !target.is_png_sequence, target.is_png_sequence)) {
    status_banner_ = "Refused deleting export outside Exports directory.";
    return;
  }

  if (!target.is_png_sequence) {
    video_player_.invalidate_file(target.path);
    audio_playback_.invalidate_file(target.path);
    invalidate_bg_waveform(target.path);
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
  ++sequence_gen_;
  sequence_transport_.set_duration(sequence_.duration());
}

void DirectorUI::select_source_take(int take_index) {
  if (take_index >= 0 && take_index < static_cast<int>(takes_.size())) {
    selected_source_take_ = take_index;
    const auto &sel = takes_[static_cast<std::size_t>(take_index)];
    const double clamped_sec =
        sel.is_still_image
            ? 60.0
            : (std::isfinite(sel.duration_seconds)
                   ? std::clamp(sel.duration_seconds, 1.0, 86400.0)
                   : 60.0);
    const auto us = static_cast<std::int64_t>(std::llround(clamped_sec * 1'000'000.0));
    const Timestamp dur{us};
    const Timestamp def_out =
        sel.is_still_image
            ? Timestamp{std::chrono::seconds{4}}
            : std::min(dur, Timestamp{std::chrono::seconds{10}});
    source_transport_.set_duration(dur);
    source_transport_.seek(Timestamp::zero());
    source_transport_.mark_in();
    source_transport_.seek(def_out);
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
  const CameraRig *rig = active_rig();
  if (rig == nullptr) {
    return;
  }
  const std::string camera_id = rig->id;

  std::string take_id = "demo-take-01";
  std::string label = "Synthetic Scene";
  Timestamp take_dur{std::chrono::seconds{60}};
  bool is_still = false;
  if (take_index >= 0 && take_index < static_cast<int>(takes_.size())) {
    const auto &t = takes_[static_cast<std::size_t>(take_index)];
    take_id = t.id;
    label = t.label.empty() ? t.id : t.label;
    is_still = t.is_still_image;
    const double clamped_sec =
        is_still ? 60.0
                 : (std::isfinite(t.duration_seconds)
                        ? std::clamp(t.duration_seconds, 1.0, 86400.0)
                        : 60.0);
    take_dur = Timestamp{
        static_cast<std::int64_t>(std::llround(clamped_sec * 1'000'000.0))};
  }

  const Timestamp still_dur{static_cast<std::int64_t>(std::llround(
      std::clamp(static_cast<double>(settings_.workflow_config.default_still_duration_sec),
                 1.0, 15.0) *
      1'000'000.0))};
  const Timestamp out =
      is_still ? still_dur
               : (full_take
                      ? take_dur
                      : std::min(take_dur, Timestamp{std::chrono::seconds{10}}));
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
  const CameraRig *rig = active_rig();
  if (rig == nullptr) {
    return;
  }
  const std::string camera_id = rig->id;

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
      result.mp4_path = it->second;
      if (out_is_real_angle) {
        *out_is_real_angle = true;
      }
      return result;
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
  const CameraProfile *prof = active_profile();
  if (prof == nullptr) {
    return;
  }
  const auto &rigs = prof->rigs;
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
      try {
        push_undo_state();
        sequence_.update_clip_properties(
            clip.id, clip.speed, clip.opacity, clip.volume, clip.muted,
            clip.transition_in, clip.transition_out, cam_id);
        sync_sequence_transport();
        status_banner_ = "Assigned camera '" + cam_id + "' to '" + clip.id + "'.";
      } catch (const std::exception &error) {
        if (!undo_stack_.empty()) {
          undo_stack_.pop_back();
        }
        status_banner_ = std::string{"Cannot assign camera: "} + error.what();
      }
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
  try {
    push_undo_state();
    sequence_.remove(id);
    if (selected_clip_ >= static_cast<int>(sequence_.clips().size())) {
      selected_clip_ = static_cast<int>(sequence_.clips().size()) - 1;
    }
    sync_sequence_transport();
    status_banner_ = "Removed '" + id + "' from timeline.";
  } catch (const std::exception &error) {
    if (!undo_stack_.empty()) {
      undo_stack_.pop_back();
    }
    status_banner_ = std::string{"Cannot remove clip: "} + error.what();
  }
}

void DirectorUI::apply_workflow_defaults_on_init() noexcept {
  op_state_.hide_game_hud_on_rec =
      settings_.workflow_config.default_hide_hud_on_rec;
  timeline_snap_ = settings_.workflow_config.default_timeline_snap;
  monitor_muted_ = !settings_.workflow_config.default_monitor_audio;
}

void DirectorUI::apply_workspace_preset(int preset_id) {
  if (preset_id == 0) {
    // Dual-Pane Studio (1260x850)
    record_show_takes_pane_ = true;
    show_record_live_monitor_ = true;
    popout_monitor_ = false;
    popout_record_monitor_ = false;
    record_expanded_width_ = 1260.0F;
    pending_main_win_w_ = 1260.0F;
    pending_main_win_h_ = 850.0F;
    capture_current_workspace_to_settings();
    settings_.workspace.main_w = 1260.0F;
    settings_.workspace.main_h = 850.0F;
    save_settings_safe("Applied Dual-Pane Studio workspace preset (1260x850).");
  } else if (preset_id == 1) {
    // Compact Record Bar (690x850)
    record_show_takes_pane_ = false;
    show_record_live_monitor_ = true;
    popout_monitor_ = false;
    popout_record_monitor_ = false;
    settings_.workspace.record_compact_w = 690.0F;
    pending_tab_select_ = 0;
    pending_main_win_w_ = 690.0F;
    pending_main_win_h_ = 850.0F;
    capture_current_workspace_to_settings();
    settings_.workspace.record_compact_w = 690.0F;
    save_settings_safe("Applied Compact Record Bar workspace preset (690x850).");
  } else if (preset_id == 2) {
    // Pop-Out Dual Monitors
    record_show_takes_pane_ = true;
    show_record_live_monitor_ = true;
    popout_monitor_ = true;
    popout_record_monitor_ = true;
    op_state_.show_preview_monitor = true;
    pending_main_win_w_ = 1180.0F;
    pending_main_win_h_ = 820.0F;
    capture_current_workspace_to_settings();
    save_settings_safe("Applied Pop-Out Dual Monitors workspace preset.");
  }
}

void DirectorUI::apply_project_slate_to_lower_third() {
  sync_export_from_project(true, true);
  save_settings_safe(
      "Applied Project Title, Slate & Director to Export Lower-Third & Filename.");
}

void DirectorUI::sync_export_from_project(bool include_lower_third,
                                          bool force_filename) {
  settings_.project_config.project_name = project_name_buf_;
  settings_.project_config.director_name = director_name_buf_;
  settings_.project_config.scene_slate = scene_slate_buf_;

  auto copy_exp_buf = [](char *dst, std::size_t cap, const std::string &src) {
    std::memset(dst, 0, cap);
    const auto n = std::min<std::size_t>(src.size(), cap - 1);
    std::memcpy(dst, src.data(), n);
  };

  if (force_filename || settings_.export_config.auto_sync_from_project) {
    const std::string fname = build_project_export_filename(
        settings_.project_config, settings_.export_config.format);
    settings_.export_config.output_filename = fname;
    copy_exp_buf(export_filename_buf_, sizeof(export_filename_buf_), fname);
  }
  if (!settings_.export_config.output_folder.empty()) {
    copy_exp_buf(export_folder_buf_, sizeof(export_folder_buf_),
                 settings_.export_config.output_folder);
  }

  if (include_lower_third) {
    settings_.export_config.title_text = settings_.project_config.project_name;
    std::string sub = settings_.project_config.scene_slate;
    if (!settings_.project_config.director_name.empty()) {
      if (!sub.empty()) {
        sub += " | Dir. ";
      }
      sub += settings_.project_config.director_name;
    }
    settings_.export_config.title_subtitle = sub;
    copy_exp_buf(title_overlay_buf_, sizeof(title_overlay_buf_),
                 settings_.export_config.title_text);
    copy_exp_buf(title_subtitle_buf_, sizeof(title_subtitle_buf_),
                 settings_.export_config.title_subtitle);
  }
}

void DirectorUI::save_workspace_to_slot(int slot_idx) {
  if (slot_idx < 0 ||
      slot_idx >= static_cast<int>(settings_.workspace_slots.size())) {
    return;
  }
  const std::size_t ui = static_cast<std::size_t>(slot_idx);
  std::string slot_name = workspace_slot_name_bufs_[ui];
  if (slot_name.empty()) {
    slot_name = "Workspace " + std::to_string(slot_idx + 1);
    std::snprintf(workspace_slot_name_bufs_[ui],
                  sizeof(workspace_slot_name_bufs_[ui]), "%s",
                  slot_name.c_str());
  }
  capture_current_workspace_to_settings();
  settings_.workspace_slots[ui].name = slot_name;
  settings_.workspace_slots[ui].layout = settings_.workspace;
  settings_.workspace_slots[ui].layout.has_saved_layout = true;
  const std::string msg = "Saved layout to Workspace Slot " +
                          std::to_string(slot_idx + 1) + " ('" + slot_name +
                          "').";
  save_settings_safe(msg.c_str());
}

void DirectorUI::load_workspace_from_slot(int slot_idx) {
  if (slot_idx < 0 ||
      slot_idx >= static_cast<int>(settings_.workspace_slots.size())) {
    return;
  }
  const auto &slot = settings_.workspace_slots[static_cast<std::size_t>(slot_idx)];
  if (!slot.layout.has_saved_layout) {
    status_banner_ = "Workspace Slot " + std::to_string(slot_idx + 1) +
                     " has no saved layout yet.";
    return;
  }
  settings_.workspace = slot.layout;
  apply_workspace_from_settings(true);
  status_banner_ = "Loaded Workspace Slot " + std::to_string(slot_idx + 1) +
                   " ('" + slot.name + "').";
}

void DirectorUI::create_new_project_scaffold() {
  try {
    settings_.project_config.project_name = project_name_buf_;
    settings_.project_config.director_name = director_name_buf_;
    settings_.project_config.scene_slate = scene_slate_buf_;
    settings_.project_config.notes = project_notes_buf_;
    if (settings_.project_config.project_name.empty()) {
      settings_.project_config.project_name = "Untitled Skyrim Film";
    }

    std::string slug = sanitize_shot_id(settings_.project_config.project_name);
    if (slug.empty()) {
      slug = "skyrim_project";
    }

    const std::filesystem::path proj_root =
        default_takes_dir_.parent_path() / "Projects" / slug;
    if (!is_safe_local_shell_path(proj_root)) {
      status_banner_ = "New project failed: unsafe local path.";
      return;
    }

    const std::filesystem::path takes_dir = proj_root / "Takes";
    const std::filesystem::path exports_dir = proj_root / "Exports";
    const std::filesystem::path shots_dir = proj_root / "Screenshots";
    const std::filesystem::path projects_dir = proj_root / "Projects";
    const std::filesystem::path proj_file =
        projects_dir / (slug + ".scproj.json");

    std::error_code ec;
    std::filesystem::create_directories(takes_dir, ec);
    if (!ec) {
      std::filesystem::create_directories(exports_dir, ec);
    }
    if (!ec) {
      std::filesystem::create_directories(shots_dir, ec);
    }
    if (!ec) {
      std::filesystem::create_directories(projects_dir, ec);
    }
    if (ec || is_reparse_point(proj_root)) {
      status_banner_ = "New project failed: cannot create project folders.";
      return;
    }

    settings_.storage_config.takes_folder = path_to_utf8(takes_dir);
    settings_.export_config.output_folder = path_to_utf8(exports_dir);
    settings_.storage_config.screenshots_folder = path_to_utf8(shots_dir);
    settings_.project_config.project_file = path_to_utf8(proj_file);

    sequence_ = EditSequence{};
    undo_stack_.clear();
    redo_stack_.clear();
    selected_clip_ = -1;
    preview_sequence_mode_ = false;
    sync_sequence_transport();

    save_sequence_project(sequence_, proj_file);
    record_recent_project(settings_.project_config,
                          settings_.project_config.project_file);
    sync_export_from_project(true, true);
    sync_text_buffers_from_settings();
    save_settings_safe("Created new project workspace and folders.");
    scan_takes_directory();
    scan_exports_directory();
    refresh_storage_status();
    status_banner_ =
        "Created new project '" + settings_.project_config.project_name +
        "' at " + path_to_utf8(proj_root) + ".";
    show_hud_toast("New Project Ready: " + settings_.project_config.project_name,
                   3.5);
  } catch (const std::exception &error) {
    status_banner_ = std::string{"New project failed: "} + error.what();
  }
}

void DirectorUI::save_project_file() {
  try {
    settings_.project_config.project_name = project_name_buf_;
    settings_.project_config.director_name = director_name_buf_;
    settings_.project_config.scene_slate = scene_slate_buf_;
    settings_.project_config.notes = project_notes_buf_;

    const auto path = utf8_to_path(project_path_buf_);
    if (!is_safe_local_shell_path(path)) {
      status_banner_ = "Project save failed: unsafe or remote file path.";
      return;
    }
    if (path.has_parent_path()) {
      std::error_code dir_ec;
      std::filesystem::create_directories(path.parent_path(), dir_ec);
    }
    save_sequence_project(sequence_, path);
    settings_.project_config.project_file = path_to_utf8(path);
    record_recent_project(settings_.project_config,
                          settings_.project_config.project_file);
    try {
      save_director_settings(settings_, ini_path_);
    } catch (const std::exception &) {
    }
    status_banner_ = "Saved sequence project (" +
                     std::to_string(sequence_.clips().size()) + " clips) to " +
                     path_to_utf8(path.filename()) + ".";
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Project save failed: "} + error.what();
  }
}

void DirectorUI::load_project_from_path(const std::filesystem::path &path) {
  try {
    if (!is_safe_local_shell_path(path)) {
      status_banner_ = "Project load failed: unsafe or remote file path.";
      return;
    }
    EditSequence loaded = load_sequence_project(path);
    push_undo_state();
    sequence_ = std::move(loaded);
    int max_cut_num = 0;
    for (const auto &c : sequence_.clips()) {
      if (c.id.size() > 4 && c.id.compare(0, 4, "cut-") == 0) {
        int parsed_num = 0;
        const char *begin = c.id.data() + 4;
        const char *end = c.id.data() + c.id.size();
        const auto [ptr, ec] = std::from_chars(begin, end, parsed_num);
        if (ec == std::errc{} && ptr == end && parsed_num > 0 &&
            parsed_num < 100'000'000) {
          max_cut_num = std::max(max_cut_num, parsed_num);
        }
      }
    }
    next_clip_number_ = std::max(next_clip_number_, max_cut_num + 1);
    selected_clip_ = sequence_.clips().empty() ? -1 : 0;
    preview_sequence_mode_ = !sequence_.clips().empty();
    sync_sequence_transport();

    settings_.project_config.project_file = path_to_utf8(path);
    if (to_lower_copy(path.stem().stem().string()) != "" &&
        (settings_.project_config.project_name.empty() ||
         settings_.project_config.project_name == "Untitled Skyrim Film")) {
      std::string derived = path.stem().stem().string();
      if (!derived.empty() && derived != "SkyrimCinemaProject") {
        settings_.project_config.project_name = derived;
      }
    }

    bool switched_folders = false;
    if (to_lower_copy(path.parent_path().filename().string()) == "projects") {
      const std::filesystem::path proj_root = path.parent_path().parent_path();
      std::error_code ec;
      if (is_safe_local_shell_path(proj_root) &&
          std::filesystem::is_directory(proj_root / "Takes", ec) && !ec &&
          std::filesystem::is_directory(proj_root / "Exports", ec) && !ec) {
        settings_.storage_config.takes_folder =
            path_to_utf8(proj_root / "Takes");
        settings_.export_config.output_folder =
            path_to_utf8(proj_root / "Exports");
        if (std::filesystem::is_directory(proj_root / "Screenshots", ec) &&
            !ec) {
          settings_.storage_config.screenshots_folder =
              path_to_utf8(proj_root / "Screenshots");
        }
        switched_folders = true;
      }
    }

    record_recent_project(settings_.project_config,
                          settings_.project_config.project_file);
    if (settings_.export_config.auto_sync_from_project) {
      sync_export_from_project(false, true);
    }
    sync_text_buffers_from_settings();
    if (switched_folders) {
      scan_takes_directory();
      scan_exports_directory();
      refresh_storage_status();
    }
    try {
      save_director_settings(settings_, ini_path_);
    } catch (const std::exception &) {
    }
    status_banner_ =
        "Loaded sequence project (" +
        std::to_string(sequence_.clips().size()) + " clips)" +
        (switched_folders ? " and switched to project Takes/Exports folders."
                          : ".");
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Project load failed: "} + error.what();
  }
}

void DirectorUI::load_project_file() {
  load_project_from_path(utf8_to_path(project_path_buf_));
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
      settings_.export_config.title_subtitle = title_subtitle_buf_;
      settings_.storage_config.takes_folder = takes_folder_buf_;
      settings_.storage_config.screenshots_folder = screenshots_folder_buf_;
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

void DirectorUI::apply_ui_theme(int theme_id) noexcept {
  const int clamped = std::clamp(theme_id, 0, 5);
  applied_ui_theme_ = clamped;

  ImGuiStyle &style = ImGui::GetStyle();
  ImGui::StyleColorsDark(&style);
  style.WindowRounding = 5.0F;
  style.ChildRounding = 4.0F;
  style.FrameRounding = 4.0F;
  style.PopupRounding = 4.0F;
  style.ScrollbarRounding = 4.0F;
  style.GrabRounding = 3.0F;
  style.TabRounding = 4.0F;
  style.FrameBorderSize = 1.0F;
  style.ChildBorderSize = 1.0F;
  style.WindowPadding = ImVec2(10.0F, 8.0F);
  style.FramePadding = ImVec2(7.0F, 4.0F);
  style.ItemSpacing = ImVec2(7.0F, 5.0F);

  if (clamped == 1) {
    // Theme 1: Original DEV Blue (classic Dear ImGui dark slate + visible filled frames)
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.085F, 0.100F, 0.132F, 0.90F);
    style.Colors[ImGuiCol_Border] = ImVec4(0.280F, 0.340F, 0.440F, 0.65F);
    return;
  }

  ImVec4 *c = style.Colors;
  auto set_palette = [&](ImVec4 win_bg, ImVec4 child_bg, ImVec4 frame_bg,
                         ImVec4 frame_hov, ImVec4 border, ImVec4 text,
                         ImVec4 text_dis, ImVec4 title_bg, ImVec4 title_act,
                         ImVec4 accent, ImVec4 accent_hov, ImVec4 accent_act) {
    c[ImGuiCol_WindowBg] = win_bg;
    c[ImGuiCol_ChildBg] = child_bg;
    c[ImGuiCol_PopupBg] = ImVec4(child_bg.x, child_bg.y, child_bg.z, 0.96F);
    c[ImGuiCol_Border] = border;
    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = text_dis;
    c[ImGuiCol_TitleBg] = title_bg;
    c[ImGuiCol_TitleBgActive] = title_act;
    c[ImGuiCol_TitleBgCollapsed] = title_bg;
    c[ImGuiCol_FrameBg] = frame_bg;
    c[ImGuiCol_FrameBgHovered] = frame_hov;
    c[ImGuiCol_FrameBgActive] = accent_act;
    c[ImGuiCol_Button] = frame_hov;
    c[ImGuiCol_ButtonHovered] = accent_hov;
    c[ImGuiCol_ButtonActive] = accent_act;
    c[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.42F);
    c[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.72F);
    c[ImGuiCol_HeaderActive] = accent;
    c[ImGuiCol_Tab] = frame_bg;
    c[ImGuiCol_TabHovered] = accent_hov;
    c[ImGuiCol_TabSelected] = accent;
    c[ImGuiCol_TabDimmed] = title_bg;
    c[ImGuiCol_TabDimmedSelected] =
        ImVec4(accent.x * 0.75F, accent.y * 0.75F, accent.z * 0.75F, 1.0F);
    c[ImGuiCol_CheckMark] = accent_hov;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accent_hov;
    c[ImGuiCol_ResizeGrip] = ImVec4(accent.x, accent.y, accent.z, 0.30F);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(accent.x, accent.y, accent.z, 0.72F);
    c[ImGuiCol_ResizeGripActive] = accent;
    c[ImGuiCol_TableHeaderBg] = title_act;
    c[ImGuiCol_TableBorderStrong] = border;
    c[ImGuiCol_TableBorderLight] =
        ImVec4(border.x, border.y, border.z, border.w * 0.45F);
    c[ImGuiCol_Separator] = border;
    c[ImGuiCol_SeparatorHovered] = accent;
  };

  if (clamped == 0) {
    // 0: Cinema Dark Studio (Default) — obsidian slate + subtle Nordic brass accents
    set_palette(
        ImVec4(0.063F, 0.075F, 0.102F, 0.96F),
        ImVec4(0.082F, 0.098F, 0.133F, 0.92F),
        ImVec4(0.118F, 0.145F, 0.200F, 1.00F),
        ImVec4(0.165F, 0.204F, 0.282F, 1.00F),
        ImVec4(0.240F, 0.290F, 0.380F, 0.72F),
        ImVec4(0.935F, 0.925F, 0.895F, 1.00F),
        ImVec4(0.560F, 0.600F, 0.670F, 1.00F),
        ImVec4(0.045F, 0.055F, 0.078F, 1.00F),
        ImVec4(0.095F, 0.118F, 0.165F, 1.00F),
        ImVec4(0.620F, 0.470F, 0.210F, 1.00F),
        ImVec4(0.785F, 0.615F, 0.330F, 1.00F),
        ImVec4(0.510F, 0.380F, 0.160F, 1.00F));
  } else if (clamped == 2) {
    // 2: I. Moth Priest's Codex — dark Apocrypha vellum + parchment & crimson seal accents
    set_palette(
        ImVec4(0.095F, 0.078F, 0.063F, 0.96F),
        ImVec4(0.125F, 0.104F, 0.084F, 0.92F),
        ImVec4(0.175F, 0.142F, 0.114F, 1.00F),
        ImVec4(0.240F, 0.192F, 0.150F, 1.00F),
        ImVec4(0.450F, 0.340F, 0.200F, 0.75F),
        ImVec4(0.953F, 0.918F, 0.847F, 1.00F),
        ImVec4(0.660F, 0.590F, 0.490F, 1.00F),
        ImVec4(0.070F, 0.055F, 0.045F, 1.00F),
        ImVec4(0.150F, 0.115F, 0.085F, 1.00F),
        ImVec4(0.550F, 0.176F, 0.100F, 1.00F),
        ImVec4(0.680F, 0.240F, 0.150F, 1.00F),
        ImVec4(0.440F, 0.130F, 0.070F, 1.00F));
  } else if (clamped == 3) {
    // 3: II. Mzulft Oculory — Blackreach basalt + tonal brass & teal accents
    set_palette(
        ImVec4(0.043F, 0.059F, 0.075F, 0.96F),
        ImVec4(0.065F, 0.090F, 0.118F, 0.92F),
        ImVec4(0.095F, 0.140F, 0.175F, 1.00F),
        ImVec4(0.135F, 0.205F, 0.245F, 1.00F),
        ImVec4(0.550F, 0.430F, 0.220F, 0.72F),
        ImVec4(0.920F, 0.910F, 0.865F, 1.00F),
        ImVec4(0.540F, 0.620F, 0.640F, 1.00F),
        ImVec4(0.030F, 0.045F, 0.060F, 1.00F),
        ImVec4(0.078F, 0.115F, 0.145F, 1.00F),
        ImVec4(0.240F, 0.480F, 0.450F, 1.00F),
        ImVec4(0.785F, 0.615F, 0.330F, 1.00F),
        ImVec4(0.180F, 0.370F, 0.350F, 1.00F));
  } else if (clamped == 4) {
    // 4: III. Solitude Projection Room — 35mm darkroom + tungsten amber accents
    set_palette(
        ImVec4(0.039F, 0.039F, 0.051F, 0.97F),
        ImVec4(0.075F, 0.075F, 0.094F, 0.93F),
        ImVec4(0.118F, 0.112F, 0.135F, 1.00F),
        ImVec4(0.170F, 0.155F, 0.175F, 1.00F),
        ImVec4(0.480F, 0.340F, 0.180F, 0.70F),
        ImVec4(0.945F, 0.915F, 0.865F, 1.00F),
        ImVec4(0.600F, 0.560F, 0.520F, 1.00F),
        ImVec4(0.028F, 0.028F, 0.036F, 1.00F),
        ImVec4(0.110F, 0.095F, 0.085F, 1.00F),
        ImVec4(0.720F, 0.440F, 0.170F, 1.00F),
        ImVec4(0.860F, 0.560F, 0.240F, 1.00F),
        ImVec4(0.580F, 0.340F, 0.120F, 1.00F));
  } else {
    // 5: IV. Sovngarde Sky-Map — midnight High Hrothgar indigo + aurora emerald accents
    set_palette(
        ImVec4(0.027F, 0.051F, 0.090F, 0.96F),
        ImVec4(0.051F, 0.086F, 0.149F, 0.92F),
        ImVec4(0.082F, 0.133F, 0.220F, 1.00F),
        ImVec4(0.118F, 0.195F, 0.305F, 1.00F),
        ImVec4(0.220F, 0.560F, 0.500F, 0.72F),
        ImVec4(0.895F, 0.925F, 0.960F, 1.00F),
        ImVec4(0.520F, 0.610F, 0.720F, 1.00F),
        ImVec4(0.020F, 0.036F, 0.068F, 1.00F),
        ImVec4(0.065F, 0.120F, 0.200F, 1.00F),
        ImVec4(0.200F, 0.560F, 0.480F, 1.00F),
        ImVec4(0.345F, 0.820F, 0.710F, 1.00F),
        ImVec4(0.150F, 0.440F, 0.380F, 1.00F));
  }
}

void DirectorUI::capture_current_workspace_to_settings() {
  auto &ws = settings_.workspace;
  ws.has_saved_layout = true;
  if (cur_main_w_ >= 460.0F && cur_main_h_ >= 360.0F) {
    ws.main_x = cur_main_x_;
    ws.main_y = cur_main_y_;
    ws.main_h = cur_main_h_;
    if (last_active_tab_ == 0 && !record_show_takes_pane_) {
      ws.record_compact_w = std::clamp(cur_main_w_, 480.0F, 960.0F);
      ws.main_w = std::max(record_expanded_width_, 1160.0F);
    } else {
      ws.main_w = cur_main_w_;
      record_expanded_width_ = std::max(cur_main_w_, 1160.0F);
    }
  }
  ws.record_show_takes_pane = record_show_takes_pane_;
  ws.show_record_live_monitor = show_record_live_monitor_;
  ws.record_monitor_height = std::clamp(record_monitor_height_, 120.0F, 600.0F);
  ws.popout_nle_monitor = popout_monitor_;
  if (cur_pop_nle_w_ >= 320.0F && cur_pop_nle_h_ >= 240.0F) {
    ws.popout_nle_x = cur_pop_nle_x_;
    ws.popout_nle_y = cur_pop_nle_y_;
    ws.popout_nle_w = cur_pop_nle_w_;
    ws.popout_nle_h = cur_pop_nle_h_;
  }
  ws.popout_record_monitor = popout_record_monitor_;
  if (cur_pop_rec_w_ >= 320.0F && cur_pop_rec_h_ >= 240.0F) {
    ws.popout_rec_x = cur_pop_rec_x_;
    ws.popout_rec_y = cur_pop_rec_y_;
    ws.popout_rec_w = cur_pop_rec_w_;
    ws.popout_rec_h = cur_pop_rec_h_;
  }
  ws.show_viewfinder = op_state_.show_preview_monitor;
  if (cur_vf_w_ >= 280.0F && cur_vf_h_ >= 220.0F) {
    ws.viewfinder_x = cur_vf_x_;
    ws.viewfinder_y = cur_vf_y_;
    ws.viewfinder_w = cur_vf_w_;
    ws.viewfinder_h = cur_vf_h_;
  }
}

void DirectorUI::apply_workspace_from_settings(bool force_reapply) noexcept {
  const auto &ws = settings_.workspace;
  if (!ws.has_saved_layout && !force_reapply) {
    return;
  }
  record_show_takes_pane_ = ws.record_show_takes_pane;
  show_record_live_monitor_ = ws.show_record_live_monitor;
  record_monitor_height_ = std::clamp(ws.record_monitor_height, 120.0F, 600.0F);
  popout_monitor_ = ws.popout_nle_monitor;
  popout_record_monitor_ = ws.popout_record_monitor;
  op_state_.show_preview_monitor = ws.show_viewfinder;
  record_expanded_width_ = std::max(ws.main_w, 1140.0F);

  if (ws.has_saved_layout || force_reapply) {
    pending_main_win_x_ = ws.main_x;
    pending_main_win_y_ = ws.main_y;
    pending_main_win_w_ =
        (last_active_tab_ == 0 && !ws.record_show_takes_pane)
            ? std::clamp(ws.record_compact_w, 660.0F, 920.0F)
            : std::max(ws.main_w, 540.0F);
    pending_main_win_h_ = std::max(ws.main_h, 420.0F);
    pending_apply_popout_nle_rect_ = true;
    pending_apply_popout_rec_rect_ = true;
    pending_apply_viewfinder_rect_ = true;
  }
}

void DirectorUI::render(bool &panel_open, double delta_seconds) {
  panel_open_ref_ = panel_open;
  if (!panel_open) {
    return;
  }
  if (applied_ui_theme_ != settings_.ui_theme) {
    apply_ui_theme(settings_.ui_theme);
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
      if (synced_audio_takes_gen_ != takes_gen_) {
        std::vector<AudioPlaybackTake> ap_takes;
        ap_takes.reserve(takes_.size());
        for (const auto &t : takes_) {
          if (!t.mp4_path.empty()) {
            ap_takes.push_back(AudioPlaybackTake{t.id, t.mp4_path});
          }
        }
        audio_playback_.set_takes(std::move(ap_takes));
        synced_audio_takes_gen_ = takes_gen_;
      }
      if (synced_audio_sequence_gen_ != sequence_gen_) {
        audio_playback_.set_sequence(sequence_);
        synced_audio_sequence_gen_ = sequence_gen_;
      }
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
  const float width = std::min(1260.0F, io.DisplaySize.x * 0.94F);
  const float height = std::min(860.0F, io.DisplaySize.y * 0.92F);
  ImGui::SetNextWindowSizeConstraints(ImVec2(540.0F, 420.0F),
                                      ImVec2(FLT_MAX, FLT_MAX));
  if (pending_main_win_w_ > 0.0F) {
    const float apply_w = std::clamp(pending_main_win_w_, 540.0F,
                                     std::max(540.0F, io.DisplaySize.x * 0.98F));
    const float apply_h = std::clamp(
        (pending_main_win_h_ > 0.0F) ? pending_main_win_h_ : cur_main_h_,
        420.0F, std::max(420.0F, io.DisplaySize.y * 0.96F));
    ImGui::SetNextWindowSize(ImVec2(apply_w, apply_h), ImGuiCond_Always);
    pending_main_win_w_ = -1.0F;
    pending_main_win_h_ = -1.0F;
  } else {
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_FirstUseEver);
  }
  if (pending_main_win_x_ >= 0.0F && pending_main_win_y_ >= 0.0F) {
    ImGui::SetNextWindowPos(
        ImVec2(std::clamp(pending_main_win_x_, 0.0F,
                          std::max(0.0F, io.DisplaySize.x - 200.0F)),
               std::clamp(pending_main_win_y_, 0.0F,
                          std::max(0.0F, io.DisplaySize.y - 120.0F))),
        ImGuiCond_Always);
    pending_main_win_x_ = -1.0F;
    pending_main_win_y_ = -1.0F;
  } else {
    ImGui::SetNextWindowPos(ImVec2((io.DisplaySize.x - width) * 0.5F,
                                   (io.DisplaySize.y - height) * 0.5F),
                            ImGuiCond_FirstUseEver);
  }
  ImGui::SetNextWindowBgAlpha(settings_.panel_opacity);

  if (!ImGui::Begin("Skyrim Cinema - Director NLE", &panel_open,
                    ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    panel_open_ref_ = panel_open;
    record_tab_active_ = false;
    return;
  }
  panel_open_ref_ = panel_open;
  {
    const ImVec2 win_pos = ImGui::GetWindowPos();
    const ImVec2 win_sz = ImGui::GetWindowSize();
    cur_main_x_ = win_pos.x;
    cur_main_y_ = win_pos.y;
    cur_main_w_ = win_sz.x;
    cur_main_h_ = win_sz.y;
    if ((last_active_tab_ != 0 || record_show_takes_pane_) &&
        win_sz.x >= 960.0F) {
      record_expanded_width_ = win_sz.x;
    }
  }

  const char *proj_title =
      (project_name_buf_[0] != '\0')
          ? project_name_buf_
          : (settings_.project_config.project_name.empty()
                 ? "Untitled Skyrim Film"
                 : settings_.project_config.project_name.c_str());
  const char *slate_lbl =
      (scene_slate_buf_[0] != '\0')
          ? scene_slate_buf_
          : (settings_.project_config.scene_slate.empty()
                 ? "Scene 01"
                 : settings_.project_config.scene_slate.c_str());
  ImGui::Text(
      "Project: %s [%s]  |  Panel: %s  |  Rec Start: %s  |  Pause: %s  |  Stop: %s  |  Esc: Close",
      proj_title, slate_lbl,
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

  record_tab_active_ = false;
  int active_tab_now = last_active_tab_;
  const int req_tab = pending_tab_select_;
  pending_tab_select_ = -1;
  if (ImGui::BeginTabBar("DirectorTabs")) {
    if (ImGui::BeginTabItem("Record", nullptr,
                            (req_tab == 0) ? ImGuiTabItemFlags_SetSelected : 0)) {
      active_tab_now = 0;
      record_tab_active_ = true;
      render_record_tab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Edit (NLE)", nullptr,
                            (req_tab == 1) ? ImGuiTabItemFlags_SetSelected : 0)) {
      active_tab_now = 1;
      render_edit_tab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Export", nullptr,
                            (req_tab == 2) ? ImGuiTabItemFlags_SetSelected : 0)) {
      active_tab_now = 2;
      render_export_tab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Settings", nullptr,
                            (req_tab == 3) ? ImGuiTabItemFlags_SetSelected : 0)) {
      active_tab_now = 3;
      render_settings_tab();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  if (active_tab_now != last_active_tab_) {
    if (last_active_tab_ == 0 && !record_show_takes_pane_ &&
        active_tab_now != 0) {
      pending_main_win_w_ = std::max(record_expanded_width_, 1160.0F);
      pending_main_win_h_ = cur_main_h_;
    } else if (active_tab_now == 0 && !record_show_takes_pane_) {
      pending_main_win_w_ =
          std::clamp(settings_.workspace.record_compact_w, 660.0F, 880.0F);
      pending_main_win_h_ = cur_main_h_;
    }
    last_active_tab_ = active_tab_now;
  }

  ImGui::End();
}

void DirectorUI::render_popout_monitor() {
  if (popout_monitor_ && panel_open_ref_) {
    if (pending_apply_popout_nle_rect_) {
      const auto &ws = settings_.workspace;
      if (ws.popout_nle_x >= 0.0F && ws.popout_nle_y >= 0.0F) {
        ImGui::SetNextWindowPos(ImVec2(ws.popout_nle_x, ws.popout_nle_y),
                                ImGuiCond_Always);
      }
      ImGui::SetNextWindowSize(ImVec2(ws.popout_nle_w, ws.popout_nle_h),
                               ImGuiCond_Always);
      pending_apply_popout_nle_rect_ = false;
    } else {
      ImGui::SetNextWindowSize(ImVec2(680.0F, 480.0F), ImGuiCond_FirstUseEver);
    }
    if (ImGui::Begin("Skyrim Cinema - Video Monitor", &popout_monitor_,
                     ImGuiWindowFlags_NoCollapse)) {
      const ImVec2 pp = ImGui::GetWindowPos();
      const ImVec2 ps = ImGui::GetWindowSize();
      cur_pop_nle_x_ = pp.x;
      cur_pop_nle_y_ = pp.y;
      cur_pop_nle_w_ = ps.x;
      cur_pop_nle_h_ = ps.y;
      const ImVec2 avail = ImGui::GetContentRegionAvail();
      render_video_monitor_pane(std::max(240.0F, avail.y), false);
    }
    ImGui::End();
  }

  if (popout_record_monitor_ && !profiles_.empty()) {
    selected_profile_ =
        std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
    auto &rigs = profiles_[static_cast<std::size_t>(selected_profile_)].rigs;
    if (!rigs.empty()) {
      selected_rig_ =
          std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
      auto &rig = rigs[static_cast<std::size_t>(selected_rig_)];
      auto &lk = op_state_.slot_locks[static_cast<std::size_t>(selected_rig_)];
      if (pending_apply_popout_rec_rect_) {
        const auto &ws = settings_.workspace;
        if (ws.popout_rec_x >= 0.0F && ws.popout_rec_y >= 0.0F) {
          ImGui::SetNextWindowPos(ImVec2(ws.popout_rec_x, ws.popout_rec_y),
                                  ImGuiCond_Always);
        }
        ImGui::SetNextWindowSize(ImVec2(ws.popout_rec_w, ws.popout_rec_h),
                                 ImGuiCond_Always);
        pending_apply_popout_rec_rect_ = false;
      } else {
        ImGui::SetNextWindowSize(ImVec2(500.0F, 360.0F), ImGuiCond_FirstUseEver);
      }
      if (ImGui::Begin("Skyrim Cinema - Live Camera Monitor",
                       &popout_record_monitor_, ImGuiWindowFlags_NoCollapse)) {
        const ImVec2 rp = ImGui::GetWindowPos();
        const ImVec2 rs = ImGui::GetWindowSize();
        cur_pop_rec_x_ = rp.x;
        cur_pop_rec_y_ = rp.y;
        cur_pop_rec_w_ = rs.x;
        cur_pop_rec_h_ = rs.y;
        if (ImGui::SmallButton("Screenshot##PopLive")) {
          request_screenshot_capture();
        }
        ui_tooltip("Capture an uncompressed HUD-free PNG still (screencapture-NNN.png) straight from Skyrim's video framebuffer.");
        ImGui::SameLine();
        if (ImGui::SmallButton(lk.locked ? "Unlock (L)##PopLive"
                                         : "Lock Off (L)##PopLive")) {
          toggle_selected_rig_lock();
        }
        ui_tooltip("Lock Off (L) or unlock this camera rig so bumps and movement cannot disturb your shot framing.");
        ImGui::SameLine();
        if (ImGui::SmallButton(
                op_state_.view_mode == CameraViewMode::first_person
                    ? "3rd-P (F)##PopLive"
                    : "1st-P (F)##PopLive")) {
          op_state_.view_mode =
              (op_state_.view_mode == CameraViewMode::first_person)
                  ? CameraViewMode::third_person
                  : CameraViewMode::first_person;
          live_camera_preview_ = true;
        }
        ui_tooltip("Toggle 1st-Person (through-the-lens) and 3rd-Person (Set Observer showing 3D camera props).");
        ImGui::SameLine();
        ImGui::Checkbox("Safe##PopLive", &show_safe_guides_);
        ui_tooltip("Show 5% Action Safe and 10% Title Safe margin guides.");
        ImGui::SameLine();
        ImGui::Checkbox("Thirds##PopLive", &show_thirds_guide_);
        ui_tooltip("Show Rule-of-Thirds grid lines and intersection power points.");
        ImGui::SameLine();
        ImGui::Checkbox("Golden##PopLive", &show_golden_guide_);
        ui_tooltip("Show Golden Ratio (Phi 1.618) grid and spiral framing guide.");
        ImGui::SameLine();
        {
          char rot_lbl[24]{};
          std::snprintf(rot_lbl, sizeof(rot_lbl), "Rot %d##PopLive",
                        (golden_guide_rotation_ % 4) * 90);
          if (ImGui::SmallButton(rot_lbl)) {
            show_golden_guide_ = true;
            golden_guide_rotation_ = (golden_guide_rotation_ + 1) % 4;
          }
          ui_tooltip("Rotate the Golden Ratio spiral 90 degrees clockwise on each click (0 / 90 / 180 / 270 deg).");
        }

        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float max_w = std::max(180.0F, avail.x);
        const float max_h = std::max(100.0F, avail.y);
        float vw = max_w;
        float vh = vw * (9.0F / 16.0F);
        if (vh > max_h) {
          vh = max_h;
          vw = vh * (16.0F / 9.0F);
        }
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 p1(p0.x + vw, p0.y + vh);
        ImGui::Dummy(ImVec2(max_w, vh));
        if (ImDrawList *dl = ImGui::GetWindowDrawList()) {
          dl->PushClipRect(p0, p1, true);
          dl->AddRectFilled(p0, p1, IM_COL32(12, 14, 18, 250));
          if (live_view_srv_ != nullptr) {
            dl->AddImage(reinterpret_cast<ImTextureID>(live_view_srv_), p0, p1);
          } else {
            dl->AddText(ImVec2(p0.x + 12.0F, (p0.y + p1.y) * 0.5F),
                        IM_COL32(180, 195, 215, 220),
                        "Enable 'Director's Blocking Mode' or click a camera above to view live feed");
          }
          draw_framing_guides(dl, p0, p1, show_safe_guides_, show_thirds_guide_,
                              show_golden_guide_, golden_guide_rotation_);
          const float f_mm = fov_deg_to_focal_length_mm(rig.fov_degrees);
          char hdr[128]{};
          std::snprintf(hdr, sizeof(hdr), "[%d] %s | %.0fmm %s | f/%.1f%s",
                        selected_rig_ + 1, rig.role.c_str(),
                        static_cast<double>(f_mm),
                        focal_length_class_label(f_mm),
                        static_cast<double>(op_state_.lens.f_stop),
                        lk.locked ? " | LOCKED" : "");
          dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 20.0F),
                            IM_COL32(10, 12, 16, 180));
          dl->AddText(ImVec2(p0.x + 6.0F, p0.y + 3.0F),
                      IM_COL32(255, 228, 130, 245), hdr);
          dl->AddRect(p0, p1, IM_COL32(95, 115, 145, 220), 0.0F, 0, 1.5F);
          dl->PopClipRect();
        }
      }
      ImGui::End();
    }
  }
}

void DirectorUI::toggle_operator_mode() {
  if (op_state_.active || live_camera_preview_) {
    exit_live_cam_completely();
    status_banner_ =
        "Director's Blocking Mode OFF — Skyrim camera and controls restored.";
    return;
  }
  if (profiles_.empty()) {
    status_banner_ = "No camera profiles loaded.";
    return;
  }
  op_state_.active = true;
  op_state_.view_mode = CameraViewMode::first_person;
  op_state_.camera_mode = PlayableCameraMode::free_rig;
  op_state_.walkable_follow_mode = false;
  live_camera_preview_ = true;
  pending_cam_thumb_capture_ = true;
  pending_cam_thumb_rig_ = selected_rig_;
  if (panel_open_ref_) {
    requested_panel_open_ = false;
    panel_open_request_pending_ = true;
  }
  status_banner_ =
      "Director's Blocking Mode ON — fly with WASD+Space/C & RMB, Esc or "
      "Shift+F8 for Director NLE panel, Shift+F11 to exit.";
}

void DirectorUI::enter_live_cam_operator_from_panel() noexcept {
  if (profiles_.empty()) {
    return;
  }
  op_state_.active = true;
  op_state_.camera_mode = PlayableCameraMode::free_rig;
  op_state_.walkable_follow_mode = false;
  live_camera_preview_ = true;
  pending_cam_thumb_capture_ = true;
  pending_cam_thumb_rig_ = selected_rig_;
  status_banner_ =
      "Director's Blocking Mode (Full-Screen) — WASD+Space/C & RMB to frame, "
      "Esc or Shift+F8 to return to Director NLE, Shift+F11 to exit.";
}

void DirectorUI::exit_operator_mode() noexcept {
  op_state_.active = false;
  pending_cam_thumb_capture_ = false;
  pending_cam_thumb_rig_ = -1;
}

void DirectorUI::exit_live_cam_completely() noexcept {
  exit_operator_mode();
  live_camera_preview_ = false;
  op_state_.dutch_roll_deg = 0.0F;
  pending_one_shot_pov_cmd_ = 0;
}

void DirectorUI::select_operator_camera(int rig_index) {
  if ((!op_state_.active && !live_camera_preview_) || profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  const auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rig_index < 0 || rig_index >= static_cast<int>(rigs.size()) ||
      rig_index == selected_rig_) {
    return;
  }
  if (op_state_.view_mode == CameraViewMode::first_person) {
    pending_cam_thumb_capture_ = true;
    pending_cam_thumb_rig_ = selected_rig_;
  }
  selected_rig_ = rig_index;
  const bool is_locked =
      (rig_index < static_cast<int>(kMaxProfileRigs)) &&
      op_state_.slot_locks[static_cast<std::size_t>(rig_index)].locked;
  status_banner_ =
      "Camera switched to [" + std::to_string(rig_index + 1) + "] " +
      rigs[static_cast<std::size_t>(rig_index)].id +
      (is_locked ? " [LOCKED]." : ".");
}

void DirectorUI::step_operator_controls(const CameraOperatorInput &input,
                                        double dt_sec) {
  if ((!op_state_.active && !live_camera_preview_) || profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rigs.empty()) {
    return;
  }
  const int r_idx =
      std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);

  if (input.toggle_view_pressed &&
      op_state_.view_mode == CameraViewMode::first_person) {
    pending_cam_thumb_capture_ = true;
    pending_cam_thumb_rig_ = r_idx;
  }

  CameraRig baseline = rigs[static_cast<std::size_t>(r_idx)];
  if (p_idx < static_cast<int>(baseline_profiles_.size())) {
    const auto &bp_rigs =
        baseline_profiles_[static_cast<std::size_t>(p_idx)].rigs;
    if (r_idx < static_cast<int>(bp_rigs.size())) {
      baseline = bp_rigs[static_cast<std::size_t>(r_idx)];
    }
  }

  SolvedCameraPose current_pose{};
  if (static_cast<std::size_t>(r_idx) < live_telemetry_.rig_pose_count) {
    current_pose =
        live_telemetry_.all_rig_poses[static_cast<std::size_t>(r_idx)];
  }
  if (input.reset_rig_pressed && baseline_profiles_.empty()) {
    baseline = rigs[static_cast<std::size_t>(r_idx)];
  }

  CameraSlotLockState *lock_ptr =
      (r_idx >= 0 && r_idx < static_cast<int>(kMaxProfileRigs))
          ? &op_state_.slot_locks[static_cast<std::size_t>(r_idx)]
          : nullptr;
  const bool was_locked = (lock_ptr != nullptr) && lock_ptr->locked;
  step_camera_operator(op_state_, rigs[static_cast<std::size_t>(r_idx)],
                       baseline, current_pose, input,
                       static_cast<float>(dt_sec), lock_ptr);

  if (input.toggle_lock_pressed && lock_ptr != nullptr &&
      lock_ptr->locked != was_locked) {
    const std::string &cid = rigs[static_cast<std::size_t>(r_idx)].id;
    status_banner_ = lock_ptr->locked
                         ? ("Locked off [" + std::to_string(r_idx + 1) + "] " +
                            cid +
                            (lock_ptr->world_lock ? " (Tripod World Lock)."
                                                  : " (Follow Lock)."))
                         : ("Unlocked [" + std::to_string(r_idx + 1) + "] " +
                            cid + " for repositioning.");
  } else if (input.reset_rig_pressed && !was_locked) {
    status_banner_ = "Reset rig '" +
                     rigs[static_cast<std::size_t>(r_idx)].id +
                     "' to profile baseline.";
  } else if (input.select_focus_mode_pressed) {
    status_banner_ =
        "Lens Wheel Mode: Pull Focus (Scroll to focus, Slider / [ ] supported).";
  } else if (input.select_stops_mode_pressed) {
    status_banner_ =
        "Lens Wheel Mode: Pull Stops (Scroll for f/1.4 - f/16 aperture).";
  } else if (input.select_zoom_mode_pressed) {
    status_banner_ =
        "Lens Wheel Mode: Optical Zoom (Scroll for 8mm wide - 200mm telephoto).";
  }
}

bool DirectorUI::save_active_profile_as_custom() {
  if (profiles_.empty()) {
    return false;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  CameraProfile active = profiles_[static_cast<std::size_t>(p_idx)];

  try {
    std::error_code ec;
    if (!profiles_dir_.empty()) {
      std::filesystem::create_directories(profiles_dir_, ec);
    }

    const std::string user_name = strip_control_chars(custom_profile_name_buf_);
    auto make_slug = [](std::string_view raw) {
      std::string out;
      bool prev_dash = false;
      for (const char ch : raw) {
        if (ch >= 'a' && ch <= 'z') {
          out.push_back(ch);
          prev_dash = false;
        } else if (ch >= 'A' && ch <= 'Z') {
          out.push_back(static_cast<char>(ch - 'A' + 'a'));
          prev_dash = false;
        } else if (ch >= '0' && ch <= '9') {
          out.push_back(ch);
          prev_dash = false;
        } else if (!prev_dash && !out.empty()) {
          out.push_back('-');
          prev_dash = true;
        }
      }
      while (!out.empty() && out.back() == '-') {
        out.pop_back();
      }
      if (out.size() > 48U) {
        out.resize(48U);
      }
      return out;
    };

    if (active.builtin || !user_name.empty()) {
      std::string slug = make_slug(user_name);
      std::string base_id =
          slug.empty() ? ("custom-" + active.id) : ("custom-" + slug);
      std::string cand_id = base_id;
      int suffix = 2;
      auto id_taken = [&](std::string_view id) {
        for (const auto &p : profiles_) {
          if (p.id == id) {
            return true;
          }
        }
        return false;
      };
      while (id_taken(cand_id) && suffix < 100) {
        cand_id = base_id + "-" + std::to_string(suffix++);
      }
      // Clone directly with builtin=false so edits made on a built-in template
      // save cleanly without failing built-in immutability checks.
      CameraProfile copy = active;
      copy.id = cand_id;
      copy.name =
          user_name.empty() ? (active.name + " (Custom)") : user_name;
      copy.builtin = false;
      const auto out_path = profiles_dir_ / (cand_id + ".json");
      save_profile(copy, out_path, SaveMode::replace_existing);
      const int prev_rig = selected_rig_;
      load_profiles();
      for (int i = 0; i < static_cast<int>(profiles_.size()); ++i) {
        if (profiles_[static_cast<std::size_t>(i)].id == cand_id) {
          selected_profile_ = i;
          selected_rig_ = std::clamp(
              prev_rig, 0,
              std::max(0, static_cast<int>(
                              profiles_[static_cast<std::size_t>(i)].rigs.size()) -
                              1));
          break;
        }
      }
      std::memset(custom_profile_name_buf_, 0, sizeof(custom_profile_name_buf_));
      status_banner_ = "Saved custom setup '" + cand_id + ".json'.";
    } else {
      const auto out_path = profiles_dir_ / (active.id + ".json");
      save_profile(active, out_path, SaveMode::replace_existing);
      if (p_idx < static_cast<int>(baseline_profiles_.size())) {
        baseline_profiles_[static_cast<std::size_t>(p_idx)] = active;
      }
      status_banner_ = "Updated custom setup '" + active.id + ".json'.";
    }
    show_hud_toast(status_banner_, 3.0);
    return true;
  } catch (const std::exception &error) {
    status_banner_ = std::string{"Profile save failed: "} + error.what();
    return false;
  }
}

void DirectorUI::render_live_cam_edge_glow() {
  if (!op_state_.active && !live_camera_preview_) {
    return;
  }
  ImDrawList *dl = ImGui::GetBackgroundDrawList();
  if (dl == nullptr) {
    return;
  }
  const ImVec2 disp = ImGui::GetIO().DisplaySize;
  if (!(disp.x > 64.0F) || !(disp.y > 64.0F)) {
    return;
  }

  // Soft icy-blue/white ambient frame glow (never touches captured backbuffer)
  constexpr float kBand = 22.0F;
  const ImU32 c_outer = IM_COL32(125, 205, 255, 118);
  const ImU32 c_zero = IM_COL32(125, 205, 255, 0);
  const ImU32 c_rim = IM_COL32(225, 244, 255, 165);

  // Top edge glow
  dl->AddRectFilledMultiColor(ImVec2(0.0F, 0.0F), ImVec2(disp.x, kBand),
                              c_outer, c_outer, c_zero, c_zero);
  // Bottom edge glow
  dl->AddRectFilledMultiColor(ImVec2(0.0F, disp.y - kBand), disp.y > kBand ? ImVec2(disp.x, disp.y) : disp,
                              c_zero, c_zero, c_outer, c_outer);
  // Left edge glow
  dl->AddRectFilledMultiColor(ImVec2(0.0F, 0.0F), ImVec2(kBand, disp.y),
                              c_outer, c_zero, c_zero, c_outer);
  // Right edge glow
  dl->AddRectFilledMultiColor(ImVec2(disp.x - kBand, 0.0F), disp,
                              c_zero, c_outer, c_outer, c_zero);
  // Crisp outer 2px hairline
  dl->AddRect(ImVec2(1.0F, 1.0F), ImVec2(disp.x - 1.0F, disp.y - 1.0F), c_rim,
              0.0F, 0, 2.0F);
}

void DirectorUI::render_3d_camera_props_overlay() {
  if ((!op_state_.active && !live_camera_preview_) || !op_state_.show_3d_props ||
      op_state_.view_mode != CameraViewMode::third_person ||
      !live_telemetry_.projection.valid || live_telemetry_.rig_pose_count == 0) {
    return;
  }

  ImDrawList *dl = ImGui::GetBackgroundDrawList();
  if (dl == nullptr) {
    return;
  }
  const ImVec2 disp = ImGui::GetIO().DisplaySize;
  if (!(disp.x > 0.0F) || !(disp.y > 0.0F)) {
    return;
  }

  const float eff_focus = op_state_.lens.auto_focus
                              ? live_telemetry_.active_subject_distance
                              : op_state_.lens.focus_distance;

  const std::size_t count =
      std::min<std::size_t>(live_telemetry_.rig_pose_count, kMaxProfileRigs);
  for (std::size_t r = 0; r < count; ++r) {
    const bool is_active = (static_cast<int>(r) == selected_rig_);
    const SolvedCameraPose &pose = live_telemetry_.all_rig_poses[r];
    const auto segs = build_camera_prop_wireframe(
        pose, is_active ? eff_focus : 120.0F);

    for (const auto &seg : segs) {
      if (!is_active && seg.kind >= 3) {
        continue; // Show frustum & focus plane only for active rig
      }
      const ProjectedScreenPoint pa =
          project_world_point(live_telemetry_.projection, seg.a, disp.x, disp.y);
      const ProjectedScreenPoint pb =
          project_world_point(live_telemetry_.projection, seg.b, disp.x, disp.y);
      if (!pa.visible || !pb.visible) {
        continue;
      }

      ImU32 col = IM_COL32(115, 160, 220, 150);
      float thickness = 1.4F;
      if (is_active) {
        thickness = 2.0F;
        switch (seg.kind) {
        case 0: // camera body
          col = IM_COL32(255, 205, 65, 240);
          break;
        case 1: // matte box
          col = IM_COL32(255, 130, 45, 245);
          break;
        case 2: // tripod legs
          col = IM_COL32(185, 198, 214, 195);
          thickness = 1.5F;
          break;
        case 3: // FOV frustum
          col = IM_COL32(85, 220, 255, 165);
          thickness = 1.25F;
          break;
        case 4: // live focus plane
          col = IM_COL32(255, 105, 210, 215);
          thickness = 1.75F;
          break;
        default:
          break;
        }
      }
      dl->AddLine(ImVec2(pa.x, pa.y), ImVec2(pb.x, pb.y), col, thickness);
    }

    const ProjectedScreenPoint center = project_world_point(
        live_telemetry_.projection,
        Vector3{pose.position.x, pose.position.y, pose.position.z + 24.0F},
        disp.x, disp.y);
    if (center.visible) {
      const bool rig_locked = op_state_.slot_locks[r].locked;
      char lbl[128]{};
      if (is_active) {
        const float focal_mm = fov_deg_to_focal_length_mm(pose.fov_degrees);
        std::snprintf(lbl, sizeof(lbl),
                      "[%zu] %s%s  |  %.0fmm  f/%.1f  %.0fu", r + 1U,
                      live_telemetry_.all_rig_ids[r].c_str(),
                      rig_locked ? " [LOCKED]" : "",
                      static_cast<double>(focal_mm),
                      static_cast<double>(op_state_.lens.f_stop),
                      static_cast<double>(eff_focus));
      } else {
        std::snprintf(lbl, sizeof(lbl), "[%zu] %s%s", r + 1U,
                      live_telemetry_.all_rig_ids[r].c_str(),
                      rig_locked ? " [LOCKED]" : "");
      }
      const ImVec2 tsz = ImGui::CalcTextSize(lbl);
      const ImVec2 p0(center.x - tsz.x * 0.5F - 6.0F, center.y - tsz.y - 8.0F);
      const ImVec2 p1(center.x + tsz.x * 0.5F + 6.0F, center.y - 2.0F);
      dl->AddRectFilled(
          p0, p1,
          is_active ? IM_COL32(18, 22, 28, 215) : IM_COL32(18, 22, 28, 155),
          4.0F);
      dl->AddRect(
          p0, p1,
          is_active ? IM_COL32(255, 200, 60, 220) : IM_COL32(115, 160, 220, 140),
          4.0F);
      dl->AddText(ImVec2(p0.x + 6.0F, p0.y + 3.0F),
                  is_active ? IM_COL32(255, 235, 160, 255)
                            : IM_COL32(205, 225, 250, 210),
                  lbl);
    }
  }
}

void DirectorUI::render_operator_preview_monitor() {
  if (!op_state_.active || !op_state_.show_preview_monitor || profiles_.empty()) {
    return;
  }
  const int p_idx =
      std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
  auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
  if (rigs.empty()) {
    return;
  }
  selected_rig_ =
      std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);

  if (pending_apply_viewfinder_rect_) {
    const auto &ws = settings_.workspace;
    if (ws.viewfinder_x >= 0.0F && ws.viewfinder_y >= 0.0F) {
      ImGui::SetNextWindowPos(ImVec2(ws.viewfinder_x, ws.viewfinder_y),
                              ImGuiCond_Always);
    }
    ImGui::SetNextWindowSize(ImVec2(ws.viewfinder_w, ws.viewfinder_h),
                             ImGuiCond_Always);
    pending_apply_viewfinder_rect_ = false;
  } else {
    ImGui::SetNextWindowSize(ImVec2(410.0F, 345.0F), ImGuiCond_FirstUseEver);
  }
  ImGui::SetNextWindowBgAlpha(0.92F);
  bool keep_open = op_state_.show_preview_monitor;
  if (!ImGui::Begin("Skyrim Cinema - Camera Viewfinder", &keep_open,
                    ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    op_state_.show_preview_monitor = keep_open;
    return;
  }
  {
    const ImVec2 vp = ImGui::GetWindowPos();
    const ImVec2 vs = ImGui::GetWindowSize();
    cur_vf_x_ = vp.x;
    cur_vf_y_ = vp.y;
    cur_vf_w_ = vs.x;
    cur_vf_h_ = vs.y;
  }
  op_state_.show_preview_monitor = keep_open;

  for (int r = 0; r < static_cast<int>(rigs.size()); ++r) {
    if (r > 0) {
      ImGui::SameLine();
    }
    const bool is_sel = (r == selected_rig_);
    ImGui::PushID(8000 + r);
    ImGui::PushStyleColor(
        ImGuiCol_Button,
        is_sel ? ImVec4(0.78F, 0.56F, 0.16F, 1.0F)
               : ImVec4(0.22F, 0.26F, 0.34F, 1.0F));
    const std::string lbl = "[" + std::to_string(r + 1) + "] " + rigs[static_cast<std::size_t>(r)].id;
    if (ImGui::SmallButton(lbl.c_str())) {
      if (op_state_.view_mode == CameraViewMode::first_person) {
        pending_cam_thumb_capture_ = true;
        pending_cam_thumb_rig_ = selected_rig_;
      }
      selected_rig_ = r;
    }
    ImGui::PopStyleColor();
    ImGui::PopID();
  }
  ImGui::SameLine();
  if (ImGui::SmallButton(op_state_.view_mode == CameraViewMode::first_person
                             ? "3rd-P (F)"
                             : "1st-P (F)")) {
    if (op_state_.view_mode == CameraViewMode::first_person) {
      pending_cam_thumb_capture_ = true;
      pending_cam_thumb_rig_ = selected_rig_;
      op_state_.view_mode = CameraViewMode::third_person;
    } else {
      op_state_.view_mode = CameraViewMode::first_person;
    }
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Shot")) {
    request_screenshot_capture();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Capture clean framebuffer PNG (screencapture-NNN.png)");
  }

  auto &rig = rigs[static_cast<std::size_t>(selected_rig_)];
  auto &rig_lock = op_state_.slot_locks[static_cast<std::size_t>(selected_rig_)];
  const float controls_reserve = 148.0F;
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float box_w = std::max(160.0F, avail.x);
  const float box_h = std::max(90.0F, avail.y - controls_reserve);
  float view_w = box_w;
  float view_h = view_w * (9.0F / 16.0F);
  if (view_h > box_h) {
    view_h = box_h;
    view_w = view_h * (16.0F / 9.0F);
  }
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 p1(p0.x + view_w, p0.y + view_h);
  ImGui::Dummy(ImVec2(box_w, view_h));

  if (ImDrawList *dl = ImGui::GetWindowDrawList()) {
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, IM_COL32(14, 17, 22, 245));
    const bool show_live_1p =
        (op_state_.view_mode == CameraViewMode::first_person) &&
        (live_view_srv_ != nullptr);
    const bool have_snap =
        (cam_thumb_srv_ != nullptr) &&
        (cam_thumb_uploaded_rig_ == selected_rig_) &&
        (selected_rig_ >= 0 &&
         selected_rig_ < static_cast<int>(kMaxProfileRigs) &&
         !cam_thumb_rgba_[static_cast<std::size_t>(selected_rig_)].empty());
    if (show_live_1p) {
      dl->AddImage(reinterpret_cast<ImTextureID>(live_view_srv_), p0, p1);
    } else if (have_snap) {
      dl->AddImage(reinterpret_cast<ImTextureID>(cam_thumb_srv_), p0, p1);
    } else {
      // Clean reticle grid viewfinder when rig hasn't been snapped in 1st-P yet
      const float cx = (p0.x + p1.x) * 0.5F;
      const float cy = (p0.y + p1.y) * 0.5F;
      dl->AddLine(ImVec2(cx - 18.0F, cy), ImVec2(cx + 18.0F, cy),
                  IM_COL32(140, 170, 210, 160), 1.2F);
      dl->AddLine(ImVec2(cx, cy - 18.0F), ImVec2(cx, cy + 18.0F),
                  IM_COL32(140, 170, 210, 160), 1.2F);
      dl->AddText(ImVec2(p0.x + 10.0F, cy + 24.0F),
                  IM_COL32(175, 190, 210, 200),
                  "Switch to 1st-P (F) for live feed");
    }

    // Safe title guides, Thirds, Golden Ratio & live optical telemetry bar
    draw_framing_guides(dl, p0, p1, show_safe_guides_, show_thirds_guide_,
                        show_golden_guide_, golden_guide_rotation_);
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 20.0F),
                      IM_COL32(10, 12, 16, 175));
    const float eff_focus = op_state_.lens.auto_focus
                                ? live_telemetry_.active_subject_distance
                                : op_state_.lens.focus_distance;
    const float focal_mm = fov_deg_to_focal_length_mm(rig.fov_degrees);
    char hud[192]{};
    std::snprintf(
        hud, sizeof(hud),
        "[%d] %s | %s | %.0fmm %s | f/%.1f | %.0fu | %s%s",
        selected_rig_ + 1, rig.id.c_str(),
        op_state_.view_mode == CameraViewMode::first_person ? "1ST-P" : "3RD-P",
        static_cast<double>(focal_mm), focal_length_class_label(focal_mm),
        static_cast<double>(op_state_.lens.f_stop),
        static_cast<double>(eff_focus),
        operator_wheel_mode_label(op_state_.wheel_mode),
        rig_lock.locked ? " | LOCKED" : "");
    dl->AddText(ImVec2(p0.x + 6.0F, p0.y + 3.0F),
                IM_COL32(255, 228, 130, 245), hud);
    dl->AddRect(p0, p1, IM_COL32(95, 115, 145, 220), 0.0F, 0, 1.5F);
    dl->PopClipRect();
  }

  // Lens Pull Focus / Pull Stops / 8-200mm Zoom Controls
  ImGui::SetNextItemWidth(135.0F);
  if (ImGui::SliderFloat("Focus##OpVF", &op_state_.lens.focus_distance, 35.0F,
                         2500.0F, "%.0fu")) {
    op_state_.lens.enabled = true;
    op_state_.lens.auto_focus = false;
  }
  ImGui::SameLine();
  if (ImGui::Checkbox("Auto##OpVF", &op_state_.lens.auto_focus)) {
    op_state_.lens.enabled = true;
  }
  ImGui::SameLine();
  ImGui::Checkbox("Lens FX##OpVF", &op_state_.lens.enabled);

  ImGui::SetNextItemWidth(115.0F);
  if (ImGui::SliderFloat("f-Stop##OpVF", &op_state_.lens.f_stop, 1.4F, 16.0F,
                         "f/%.1f")) {
    op_state_.lens.enabled = true;
  }
  ImGui::SameLine();
  float lens_mm = fov_deg_to_focal_length_mm(rig.fov_degrees);
  ImGui::SetNextItemWidth(105.0F);
  if (ImGui::SliderFloat("Lens##OpVF", &lens_mm, kMinFocalLengthMm,
                         kMaxFocalLengthMm, "%.0f mm")) {
    rig.fov_degrees = focal_length_mm_to_fov_deg(lens_mm);
  }
  ImGui::SameLine();
  ImGui::TextDisabled("%s", focal_length_class_label(lens_mm));

  // Classic 35mm cinema prime quick presets
  static constexpr std::array<float, 8> kPrimePresetsMm = {{
      8.0F, 14.0F, 24.0F, 35.0F, 50.0F, 85.0F, 135.0F, 200.0F}};
  for (std::size_t pi = 0; pi < kPrimePresetsMm.size(); ++pi) {
    if (pi > 0) {
      ImGui::SameLine();
    }
    const float pmm = kPrimePresetsMm[pi];
    const bool is_prime = std::abs(lens_mm - pmm) < 1.5F;
    ImGui::PushID(8200 + static_cast<int>(pi));
    ImGui::PushStyleColor(
        ImGuiCol_Button,
        is_prime ? ImVec4(0.75F, 0.52F, 0.14F, 1.0F)
                 : ImVec4(0.20F, 0.24F, 0.30F, 1.0F));
    char plbl[16]{};
    std::snprintf(plbl, sizeof(plbl), "%.0fmm", static_cast<double>(pmm));
    if (ImGui::SmallButton(plbl)) {
      rig.fov_degrees = focal_length_mm_to_fov_deg(pmm);
    }
    ImGui::PopStyleColor();
    ImGui::PopID();
  }

  if (ImGui::SmallButton(rig_lock.locked ? "Unlock (L)##OpVF"
                                         : "Lock Off (L)##OpVF")) {
    toggle_selected_rig_lock();
  }
  ui_tooltip("Lock Off (L) or unlock this camera rig to protect framing.");
  ImGui::SameLine();
  ImGui::Checkbox("Tripod##OpVF", &rig_lock.world_lock);
  ui_tooltip("Hold exact world tripod coordinates instead of tracking actor.");
  ImGui::SameLine();
  ImGui::Checkbox("3rds##OpVF", &show_thirds_guide_);
  ui_tooltip("Toggle Rule-of-Thirds overlay.");
  ImGui::SameLine();
  ImGui::Checkbox("Phi##OpVF", &show_golden_guide_);
  ui_tooltip("Toggle Golden Ratio (Phi) grid & spiral overlay.");
  ImGui::SameLine();
  {
    char rot_lbl[24]{};
    std::snprintf(rot_lbl, sizeof(rot_lbl), "Rot %d##OpVF",
                  (golden_guide_rotation_ % 4) * 90);
    if (ImGui::SmallButton(rot_lbl)) {
      show_golden_guide_ = true;
      golden_guide_rotation_ = (golden_guide_rotation_ + 1) % 4;
    }
    ui_tooltip("Rotate the Golden Ratio spiral 90 degrees clockwise on each click (0 / 90 / 180 / 270 deg).");
  }
  if (ImGui::SmallButton("Reset (R)##OpVF")) {
    CameraOperatorInput rst{};
    rst.reset_rig_pressed = true;
    step_operator_controls(rst, 0.0);
  }
  ui_tooltip("Reset selected camera to profile baseline position, aim & lens.");
  ImGui::SameLine();
  if (ImGui::SmallButton("Save Custom##OpVF")) {
    (void)save_active_profile_as_custom();
  }
  ui_tooltip("Save all camera positions, labels & lens setups to custom JSON.");
  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68F, 0.28F, 0.16F, 1.0F));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.82F, 0.36F, 0.22F, 1.0F));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.56F, 0.22F, 0.12F, 1.0F));
  if (ImGui::SmallButton("Exit Blocking Mode##OpVF")) {
    exit_live_cam_completely();
    status_banner_ =
        "Director's Blocking Mode OFF - Skyrim camera and controls restored.";
  }
  ImGui::PopStyleColor(3);
  ui_tooltip("Turn off Director's Blocking Mode (Live 3D Cam) and return camera & controls to normal Skyrim gameplay.");
  ImGui::TextDisabled(
      "Shift+Ctrl+F+Scroll: Focus | Shift+Ctrl+V+Scroll: Stops | "
      "Shift+Ctrl+Z+Scroll: Zoom (8-200mm)");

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

void DirectorUI::render_record_live_monitor(std::vector<CameraRig> &rigs) {
  if (!show_record_live_monitor_ || rigs.empty()) {
    return;
  }
  selected_rig_ =
      std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
  const auto &rig = rigs[static_cast<std::size_t>(selected_rig_)];
  const auto &lk = op_state_.slot_locks[static_cast<std::size_t>(selected_rig_)];

  ImGui::Separator();
  ImGui::Text("Live Camera Monitor [%d: %s]", selected_rig_ + 1,
              rig.role.c_str());
  ImGui::SameLine();
  if (ImGui::SmallButton("Screenshot##RecMon")) {
    request_screenshot_capture();
  }
  ui_tooltip("Capture a clean framebuffer PNG still (screencapture-NNN.png) into Screenshots Folder without UI/overlays.");
  ImGui::SameLine();
  if (ImGui::SmallButton(popout_record_monitor_ ? "Dock##RecMon"
                                                : "Pop-Out##RecMon")) {
    popout_record_monitor_ = !popout_record_monitor_;
  }
  ui_tooltip("Detach the Live Camera Monitor into its own resizable floating window.");
  ImGui::Checkbox("Safe##RecMon", &show_safe_guides_);
  ui_tooltip("Show 5% Action Safe and 10% Title Safe framing guides.");
  ImGui::SameLine();
  ImGui::Checkbox("Thirds##RecMon", &show_thirds_guide_);
  ui_tooltip("Show Rule-of-Thirds grid lines and power-point intersections.");
  ImGui::SameLine();
  ImGui::Checkbox("Golden##RecMon", &show_golden_guide_);
  ui_tooltip("Show Golden Ratio (Phi 1.618) grid and spiral framing overlay.");
  ImGui::SameLine();
  {
    char rot_lbl[24]{};
    std::snprintf(rot_lbl, sizeof(rot_lbl), "Rot %d##RecMon",
                  (golden_guide_rotation_ % 4) * 90);
    if (ImGui::SmallButton(rot_lbl)) {
      show_golden_guide_ = true;
      golden_guide_rotation_ = (golden_guide_rotation_ + 1) % 4;
    }
    ui_tooltip("Rotate the Golden Ratio spiral 90 degrees clockwise on each click (0 / 90 / 180 / 270 deg).");
  }

  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float max_w = std::max(180.0F, avail.x);
  const float box_h = std::clamp(record_monitor_height_, 110.0F, 620.0F);
  float view_w = max_w;
  float view_h = view_w * (9.0F / 16.0F);
  if (view_h > box_h) {
    view_h = box_h;
    view_w = view_h * (16.0F / 9.0F);
  }
  const float pad_x = std::max(0.0F, (max_w - view_w) * 0.5F);
  if (pad_x > 1.0F) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad_x);
  }

  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 p1(p0.x + view_w, p0.y + view_h);
  ImGui::Dummy(ImVec2(view_w, view_h));

  if (ImDrawList *dl = ImGui::GetWindowDrawList()) {
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 15, 20, 248));
    if (live_view_srv_ != nullptr) {
      dl->AddImage(reinterpret_cast<ImTextureID>(live_view_srv_), p0, p1);
    } else {
      const char *msg = "Live feed starts when Skyrim renders frame";
      const ImVec2 tsz = ImGui::CalcTextSize(msg);
      dl->AddText(ImVec2(p0.x + (view_w - tsz.x) * 0.5F,
                         p0.y + (view_h - tsz.y) * 0.5F),
                  IM_COL32(175, 190, 210, 215), msg);
    }
    draw_framing_guides(dl, p0, p1, show_safe_guides_, show_thirds_guide_,
                        show_golden_guide_, golden_guide_rotation_);
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 20.0F),
                      IM_COL32(10, 12, 16, 178));
    const float f_mm = fov_deg_to_focal_length_mm(rig.fov_degrees);
    char hud[160]{};
    std::snprintf(hud, sizeof(hud),
                  "[%d] %s | %s | %.0fmm %s | f/%.1f%s", selected_rig_ + 1,
                  rig.role.c_str(),
                  op_state_.view_mode == CameraViewMode::first_person ? "1ST-P"
                                                                      : "3RD-P",
                  static_cast<double>(f_mm), focal_length_class_label(f_mm),
                  static_cast<double>(op_state_.lens.f_stop),
                  lk.locked ? (lk.world_lock ? " | TRIPOD LOCKED" : " | LOCKED")
                            : "");
    dl->AddText(ImVec2(p0.x + 6.0F, p0.y + 3.0F),
                IM_COL32(255, 228, 130, 245), hud);
    dl->AddRect(p0, p1, IM_COL32(105, 125, 155, 225), 0.0F, 0, 1.5F);
    dl->PopClipRect();
  }

  // Mouse-drag vertical splitter to resize Live Camera Monitor height
  const ImVec2 sp_pos = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##RecMonResizeSplitter", ImVec2(max_w, 8.0F));
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  ui_tooltip("Drag up or down with the mouse to resize the Live Camera Monitor viewport.");
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
    record_monitor_height_ =
        std::clamp(record_monitor_height_ + ImGui::GetIO().MouseDelta.y,
                   110.0F, 620.0F);
  }
  if (ImDrawList *dl = ImGui::GetWindowDrawList()) {
    const float line_y = sp_pos.y + 3.5F;
    const ImU32 sc =
        (ImGui::IsItemHovered() || ImGui::IsItemActive())
            ? IM_COL32(255, 200, 70, 220)
            : IM_COL32(105, 120, 145, 135);
    dl->AddLine(ImVec2(sp_pos.x + max_w * 0.35F, line_y),
                ImVec2(sp_pos.x + max_w * 0.65F, line_y), sc, 2.0F);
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
  const auto report =
      run_preflight(preflight_profile_snapshot(current), preflight_conditions_);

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
    if (can_start) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14F, 0.52F, 0.28F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(0.18F, 0.66F, 0.36F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            ImVec4(0.11F, 0.42F, 0.22F, 1.0F));
    }
    if (ImGui::Button(start_btn.c_str())) {
      (void)start_recording(take_label_buf_);
    }
    if (can_start) {
      ImGui::PopStyleColor(3);
    }
    ImGui::EndDisabled();
    ui_tooltip("Start recording clean H.264 video + 48 kHz WASAPI audio + .screplay v2 motion telemetry.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0F);
    ImGui::InputTextWithHint("##TakeLabel", "Scene/take label...",
                             take_label_buf_, sizeof(take_label_buf_));
    ui_tooltip("Optional human-readable scene or slate label attached to the take manifest.");
    ImGui::SameLine();
    const char *cap_presets[]{"Native", "1080p", "720p"};
    ImGui::SetNextItemWidth(82.0F);
    ImGui::Combo("##CaptureRes", &capture_res_preset_, cap_presets, 3);
    ui_tooltip("Capture resolution preset (Native swapchain, 1920x1080, or fast 1280x720 for legacy CPUs).");
    ImGui::SameLine();
    ImGui::Checkbox("Audio", &settings_.export_config.include_game_audio);
    ui_tooltip("Record Skyrim game-only 48 kHz WASAPI stereo audio into each .mp4 take.");
    ImGui::SameLine();
    ImGui::Checkbox("Live Monitor", &show_record_live_monitor_);
    ui_tooltip("Show or hide the resizable Live Camera Monitor viewport in the Record tab.");
    ImGui::SameLine();
    if (ImGui::SmallButton(record_show_takes_pane_ ? "Hide Takes >>"
                                                   : "<< Show Takes")) {
      if (record_show_takes_pane_) {
        if (cur_main_w_ >= 960.0F) {
          record_expanded_width_ = cur_main_w_;
        }
        record_show_takes_pane_ = false;
        pending_main_win_w_ =
            std::clamp(settings_.workspace.record_compact_w, 660.0F, 880.0F);
        pending_main_win_h_ = cur_main_h_;
      } else {
        if (cur_main_w_ >= 480.0F && cur_main_w_ <= 960.0F) {
          settings_.workspace.record_compact_w = cur_main_w_;
        }
        record_show_takes_pane_ = true;
        pending_main_win_w_ = std::max(record_expanded_width_, 1180.0F);
        pending_main_win_h_ = cur_main_h_;
      }
    }
    ui_tooltip("Snap-collapse or expand the right-hand Storage & Recorded Takes drawer, automatically resizing the window cleanly.");
  }
  ImGui::Separator();

  auto draw_camera_studio = [&]() {
    // 1. Primary Studio Card: Director's Blocking Mode (Live 3D Cam)
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0F);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize,
                        live_camera_preview_ ? 2.0F : 1.5F);
    ImGui::PushStyleColor(
        ImGuiCol_ChildBg,
        live_camera_preview_ ? ImVec4(0.08F, 0.19F, 0.29F, 0.94F)
                             : ImVec4(0.11F, 0.14F, 0.20F, 0.88F));
    ImGui::PushStyleColor(
        ImGuiCol_Border,
        live_camera_preview_ ? ImVec4(0.45F, 0.84F, 1.0F, 0.98F)
                             : ImVec4(0.32F, 0.56F, 0.82F, 0.88F));
    if (ImGui::BeginChild("DirectorBlockingModeCard", ImVec2(0.0F, 68.0F), true,
                          ImGuiWindowFlags_NoScrollbar |
                              ImGuiWindowFlags_NoScrollWithMouse)) {
      ImGui::PushStyleColor(
          ImGuiCol_FrameBg,
          live_camera_preview_ ? ImVec4(0.14F, 0.42F, 0.64F, 1.0F)
                               : ImVec4(0.16F, 0.24F, 0.36F, 1.0F));
      ImGui::PushStyleColor(
          ImGuiCol_FrameBgHovered,
          live_camera_preview_ ? ImVec4(0.20F, 0.56F, 0.82F, 1.0F)
                               : ImVec4(0.22F, 0.34F, 0.50F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_CheckMark,
                            ImVec4(0.65F, 0.92F, 1.0F, 1.0F));
      ImGui::PushStyleColor(
          ImGuiCol_Text,
          live_camera_preview_ ? ImVec4(0.85F, 0.96F, 1.0F, 1.0F)
                               : ImVec4(0.90F, 0.94F, 1.0F, 1.0F));
      if (ImGui::Checkbox("DIRECTOR'S BLOCKING MODE (Live 3D Cam)",
                          &live_camera_preview_)) {
        if (live_camera_preview_) {
          op_state_.camera_mode = PlayableCameraMode::free_rig;
          op_state_.walkable_follow_mode = false;
        } else {
          exit_live_cam_completely();
          status_banner_ =
              "Director's Blocking Mode OFF - camera confirmed. Press Esc or Shift+F8 to return to gameplay.";
        }
      }
      ImGui::PopStyleColor(4);
      ui_tooltip(
          "Master toggle for Full Director's Blocking Mode (shortcut: Shift+F11). "
          "While ON, screen edges glow blue/white and Esc or Shift+F8 hides/reopens this panel so you can fly, frame, and lock cameras unobstructed. "
          "Uncheck to confirm placement; then press Esc or Shift+F8 to return to normal Skyrim gameplay and standard Record/Pause/Stop controls.");
      ImGui::SameLine();
      if (live_camera_preview_) {
        ImGui::TextColored(ImVec4(0.45F, 0.90F, 1.0F, 1.0F),
                           "[ACTIVE - Esc/Shift+F8: Fly]");
      } else {
        ImGui::TextColored(ImVec4(0.60F, 0.72F, 0.88F, 1.0F),
                           "[OFF - Shift+F11]");
      }
      ImGui::SameLine();
      const float reset_btn_w = 82.0F;
      const float avail_x = ImGui::GetWindowContentRegionMax().x;
      if (avail_x - reset_btn_w > ImGui::GetCursorPosX()) {
        ImGui::SetCursorPosX(avail_x - reset_btn_w);
      }
      ImGui::PushStyleColor(ImGuiCol_Button,
                            ImVec4(0.60F, 0.20F, 0.15F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(0.78F, 0.28F, 0.21F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            ImVec4(0.48F, 0.15F, 0.11F, 1.0F));
      if (ImGui::SmallButton("Reset Keys")) {
        if (force_reset_controls_fn_) {
          force_reset_controls_fn_("RecordResetBtn", true);
        } else {
          exit_live_cam_completely();
          notify_controls_reset_toast("RecordResetBtn");
        }
      }
      ImGui::PopStyleColor(3);
      ui_tooltip("Force-restore Skyrim keyboard/mouse, ControlMap, and camera immediately (Global hotkey: Ctrl+Shift+F12).");

      if (live_camera_preview_) {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.15F, 0.50F, 0.78F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(0.22F, 0.62F, 0.92F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                              ImVec4(0.12F, 0.42F, 0.68F, 1.0F));
        if (ImGui::Button("Fly Full-Screen (Esc)")) {
          enter_live_cam_operator_from_panel();
          if (panel_open_ref_) {
            requested_panel_open_ = false;
            panel_open_request_pending_ = true;
          }
        }
        ImGui::PopStyleColor(3);
        ui_tooltip("Hide this panel and fly the active camera full-screen while Blocking Mode remains ON (press Esc or Shift+F8 to reopen panel).");
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.68F, 0.28F, 0.16F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(0.82F, 0.36F, 0.22F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                              ImVec4(0.56F, 0.22F, 0.12F, 1.0F));
        if (ImGui::Button("Exit Blocking")) {
          exit_live_cam_completely();
          status_banner_ =
              "Director's Blocking Mode OFF - camera confirmed. Press Esc or Shift+F8 to return to gameplay.";
        }
        ImGui::PopStyleColor(3);
        ui_tooltip("Confirm blocked cameras and turn off Director's Blocking Mode so Skyrim camera & controls return.");
      } else {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.16F, 0.46F, 0.74F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(0.24F, 0.58F, 0.88F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                              ImVec4(0.12F, 0.38F, 0.62F, 1.0F));
        if (ImGui::Button("Enter Blocking Mode (Shift+F11)")) {
          toggle_operator_mode();
        }
        ImGui::PopStyleColor(3);
        ui_tooltip("Turn ON Director's Blocking Mode (Shift+F11) to fly and block cameras full-screen with Viewfinder, WASD+Space/C, RMB aim, and Lens pulls.");
      }
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Button,
                            ImVec4(0.20F, 0.34F, 0.54F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(0.28F, 0.46F, 0.70F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            ImVec4(0.16F, 0.28F, 0.46F, 1.0F));
      if (ImGui::Button(op_state_.view_mode == CameraViewMode::first_person
                            ? "3rd-P View (F)"
                            : "1st-P View (F)")) {
        op_state_.view_mode =
            (op_state_.view_mode == CameraViewMode::first_person)
                ? CameraViewMode::third_person
                : CameraViewMode::first_person;
        op_state_.camera_mode = PlayableCameraMode::free_rig;
        live_camera_preview_ = true;
        op_state_.walkable_follow_mode = false;
      }
      ImGui::PopStyleColor(3);
      ui_tooltip("Switch between 1st-Person (through-the-lens framing) and 3rd-Person Set Observer (orbiting around 3D cinema camera props).");
      ImGui::SameLine();
      if (ImGui::Button("+ Add Cam") &&
          current.rigs.size() < kMaxProfileRigs) {
        add_camera_rig();
      }
      ui_tooltip("Add another camera slot (up to 4 total cameras) to this setup.");
      ImGui::SameLine();
      if (ImGui::Button("- Remove Cam") && current.rigs.size() > 1U) {
        remove_active_camera_rig();
      }
      ui_tooltip("Remove the currently selected camera slot (minimum 1 camera required).");
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);

    // 2. Profile, Recording Mode & Playable Camera Mode
    if (ImGui::BeginCombo("Camera Profile", current.name.c_str())) {
      for (int idx = 0; idx < static_cast<int>(profiles_.size()); ++idx) {
        const bool is_selected = (idx == selected_profile_);
        if (ImGui::Selectable(
                profiles_[static_cast<std::size_t>(idx)].name.c_str(),
                is_selected)) {
          selected_profile_ = idx;
          selected_rig_ = 0;
          rig_label_synced_profile_ = -1;
          op_state_.slot_locks.fill(CameraSlotLockState{});
        }
        if (is_selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }
    ui_tooltip("Select a built-in coverage template (2 cameras default) or one of your saved custom camera setups.");

    int mode = recording_mode_ == RecordingMode::timed ? 0 : 1;
    ImGui::RadioButton("Timed (20m)", &mode, 0);
    ui_tooltip("Records from Start until Stop (or 20 minutes maximum duration).");
    ImGui::SameLine();
    ImGui::RadioButton("Rolling (20m)", &mode, 1);
    ui_tooltip("Rolling acquisition mode targeting the most recent 20 minutes of action.");
    recording_mode_ =
        (mode == 0) ? RecordingMode::timed : RecordingMode::rolling;
    ImGui::SameLine();
    {
      int cam_m = static_cast<int>(op_state_.camera_mode);
      ImGui::TextDisabled("| Mode:");
      ImGui::SameLine();
      if (ImGui::RadioButton("Free 3D", &cam_m, 0)) {
        op_state_.camera_mode = PlayableCameraMode::free_rig;
        op_state_.walkable_follow_mode = false;
      }
      ui_tooltip("Cinema 3D FreeCamera rig (blocking, crane, orbit, panorama, whip pan).");
      ImGui::SameLine();
      if (ImGui::RadioButton("3rd Follow", &cam_m, 1)) {
        op_state_.camera_mode = PlayableCameraMode::third_person_follow;
        op_state_.walkable_follow_mode = true;
        exit_live_cam_completely();
      }
      ui_tooltip("Walkable 3rd-person camera where Skyrim Cinema guides zoom, offset, and lens pulls.");
      ImGui::SameLine();
      if (ImGui::RadioButton("Player POV (1st/3rd Free)", &cam_m, 2)) {
        op_state_.camera_mode = PlayableCameraMode::player_pov_free;
        op_state_.walkable_follow_mode = false;
        exit_live_cam_completely();
      }
      ui_tooltip("Live native Player camera! Freely toggle 1st/3rd POV (F), scroll out, spin around Dragonborn, and crane while recording unbroken with optional Cinema FOV, DoF & Hide HUD.");
    }

    if (op_state_.camera_mode == PlayableCameraMode::player_pov_free) {
      ImGui::Checkbox("Cinema FOV", &op_state_.pov_override_fov);
      ui_tooltip("Apply active rig's 35mm focal length FOV (leave unchecked to preserve native game FOV).");
      ImGui::SameLine();
      ImGui::Checkbox("Sync Hands FOV", &op_state_.sync_first_person_fov);
      ui_tooltip("Adapt 1st-person hands/weapon FOV safely clamped inside [55, 95] deg.");
      ImGui::SameLine();
      ImGui::Checkbox("Hide Game HUD on Rec", &op_state_.hide_game_hud_on_rec);
      ui_tooltip("Automatically hides Skyrim compass/crosshair/bars while recording and restores them on Stop/Pause/Reset.");
      ImGui::SameLine();
      if (ImGui::SmallButton("-> 1st-P")) {
        pending_one_shot_pov_cmd_ = 1;
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("-> 3rd-P")) {
        pending_one_shot_pov_cmd_ = 2;
      }
      ImGui::SameLine();
      ImGui::TextColored(
          ImVec4(0.55F, 0.92F, 0.65F, 1.0F), "[Now: %s]",
          live_telemetry_.engine_first_person ? "1ST-P" : "3RD-P");
    } else {
      ImGui::Checkbox("Hide Game HUD on Rec", &op_state_.hide_game_hud_on_rec);
      ui_tooltip("Automatically hides Skyrim compass/crosshair/bars while recording and restores them on Stop/Pause/Reset.");
    }
    ImGui::SameLine();
    ImGui::Checkbox("Mute Music", &settings_.workflow_config.mute_game_music);
    ui_tooltip("Programmatically mutes Skyrim's Game Music channel while preserving all world SFX, combat, ambient, and footsteps.");
    ImGui::SameLine();
    ImGui::Checkbox("Mute Voice", &settings_.workflow_config.mute_game_voice);
    ui_tooltip("Programmatically mutes Skyrim's Game Voice Dialogue channel while preserving all world SFX, ambient, and footsteps.");

    // 3. Camera Blocking ([1]-[4]) & 35mm Optics

    ImGui::Text("Camera Blocking (%zu / %zu):", current.rigs.size(),
                kMaxProfileRigs);
    if (ImGui::BeginTable("RigsTable", 6,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
      ImGui::TableSetupColumn("Cam");
      ImGui::TableSetupColumn("Label");
      ImGui::TableSetupColumn("Anchor");
      ImGui::TableSetupColumn("Lens");
      ImGui::TableSetupColumn("Motion");
      ImGui::TableSetupColumn("State");
      ImGui::TableHeadersRow();
      for (int r_idx = 0; r_idx < static_cast<int>(current.rigs.size());
           ++r_idx) {
        const auto &rig = current.rigs[static_cast<std::size_t>(r_idx)];
        const auto &lk = op_state_.slot_locks[static_cast<std::size_t>(r_idx)];
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const std::string slot_lbl = "[" + std::to_string(r_idx + 1) + "]";
        if (ImGui::Selectable(slot_lbl.c_str(), r_idx == selected_rig_,
                              ImGuiSelectableFlags_SpanAllColumns)) {
          selected_rig_ = r_idx;
          if (rig.anchor == "player_pov") {
            op_state_.camera_mode = PlayableCameraMode::player_pov_free;
            op_state_.walkable_follow_mode = false;
            live_camera_preview_ = false;
          } else {
            op_state_.camera_mode = PlayableCameraMode::free_rig;
            live_camera_preview_ = true;
            op_state_.walkable_follow_mode = false;
          }
        }
        ui_tooltip("Click a camera row to switch live to that camera and display its feed in the Live Camera Monitor below.");
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(rig.role.c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(rig.anchor.c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%.0fmm", static_cast<double>(
                                  fov_deg_to_focal_length_mm(rig.fov_degrees)));
        ImGui::TableSetColumnIndex(4);
        ImGui::TextUnformatted(rig.motion.c_str());
        ImGui::TableSetColumnIndex(5);
        if (lk.locked) {
          ImGui::TextColored(ImVec4(0.98F, 0.78F, 0.25F, 1.0F),
                             lk.world_lock ? "TRIPOD" : "LOCKED");
        } else {
          ImGui::TextDisabled("Open");
        }
      }
      ImGui::EndTable();
    }

    if (!current.rigs.empty()) {
      selected_rig_ = std::clamp(selected_rig_, 0,
                                 static_cast<int>(current.rigs.size()) - 1);
      auto &active_rig = current.rigs[static_cast<std::size_t>(selected_rig_)];
      auto &active_lock =
          op_state_.slot_locks[static_cast<std::size_t>(selected_rig_)];

      if (rig_label_synced_profile_ != selected_profile_ ||
          rig_label_synced_rig_ != selected_rig_) {
        std::memset(rig_label_buf_, 0, sizeof(rig_label_buf_));
        const auto n = std::min<std::size_t>(active_rig.role.size(),
                                             sizeof(rig_label_buf_) - 1);
        std::memcpy(rig_label_buf_, active_rig.role.data(), n);
        rig_label_synced_profile_ = selected_profile_;
        rig_label_synced_rig_ = selected_rig_;
      }

      ImGui::BeginDisabled(active_lock.locked);
      ImGui::SetNextItemWidth(165.0F);
      if (ImGui::InputText("Camera Label", rig_label_buf_,
                           sizeof(rig_label_buf_))) {
        std::string clean = strip_control_chars(rig_label_buf_);
        if (clean.empty()) {
          clean = "Camera " + std::to_string(selected_rig_ + 1);
        }
        active_rig.role = clean;
      }
      ImGui::EndDisabled();
      ui_tooltip("Rename the selected camera slot (e.g. 'Wide Master', 'Hero Close-Up'). Saved with your custom camera setup.");

      if (ImGui::Button(active_lock.locked ? "Unlock Cam (L)"
                                           : "Lock Off Cam (L)")) {
        toggle_selected_rig_lock();
      }
      ui_tooltip("Lock Off (L) freezes this camera's framing and lens against accidental bumps while switching to other cameras.");
      ImGui::SameLine();
      if (ImGui::Checkbox("Tripod World Lock", &active_lock.world_lock)) {
        if (active_lock.world_lock && !active_lock.locked) {
          toggle_selected_rig_lock();
        }
      }
      ui_tooltip("Plant the locked camera at exact fixed world coordinates instead of following actor movement.");
      ImGui::SameLine();
      if (ImGui::SmallButton("Reset Rig (R)")) {
        CameraOperatorInput rst{};
        rst.reset_rig_pressed = true;
        step_operator_controls(rst, 0.0);
      }
      ui_tooltip("Reset the active unlocked camera back to its profile baseline position, aim, and focal length.");

      float lens_mm = fov_deg_to_focal_length_mm(active_rig.fov_degrees);
      ImGui::BeginDisabled(active_lock.locked);
      ImGui::SetNextItemWidth(140.0F);
      if (ImGui::SliderFloat("Lens Zoom", &lens_mm, kMinFocalLengthMm,
                             kMaxFocalLengthMm, "%.0f mm")) {
        active_rig.fov_degrees = focal_length_mm_to_fov_deg(lens_mm);
      }
      ui_tooltip("35mm full-frame equivalent focal length (8mm ultra-wide to 200mm telephoto). Chord: Shift+Ctrl+Z + Scroll.");
      ImGui::SameLine();
      ImGui::TextDisabled("%s (%.0f deg)", focal_length_class_label(lens_mm),
                          static_cast<double>(active_rig.fov_degrees));

      ImGui::SetNextItemWidth(130.0F);
      if (ImGui::SliderFloat("Focus Pull", &op_state_.lens.focus_distance,
                             35.0F, 2500.0F, "%.0fu")) {
        op_state_.lens.enabled = true;
        op_state_.lens.auto_focus = false;
      }
      ui_tooltip("Manual focus plane distance in Skyrim units. Chord: Shift+Ctrl+F + Scroll.");
      ImGui::SameLine();
      if (ImGui::Checkbox("Auto Focus", &op_state_.lens.auto_focus)) {
        op_state_.lens.enabled = true;
      }
      ui_tooltip("Continuously rack focus to keep the active subject distance sharp.");
      ImGui::SameLine();
      ImGui::Checkbox("Lens FX##Rec", &op_state_.lens.enabled);
      ui_tooltip("Enable live Skyrim ImageSpace Depth-of-Field and T-stop exposure overrides.");

      ImGui::SetNextItemWidth(130.0F);
      if (ImGui::SliderFloat("f-Stop (Stops)", &op_state_.lens.f_stop, 1.4F,
                             16.0F, "f/%.1f")) {
        op_state_.lens.enabled = true;
      }
      ui_tooltip("Cinema T-stop iris (f/1.4 bright shallow bokeh to f/16 deep focus). Chord: Shift+Ctrl+V + Scroll.");
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::Checkbox("3D Props##Rec", &op_state_.show_3d_props);
      ui_tooltip("Draw wireframe 3D cinema camera props, frustum cones, and focus planes when in 3rd-Person view.");
      ImGui::SameLine();
      ImGui::Checkbox("Viewfinder##Rec", &op_state_.show_preview_monitor);
      ui_tooltip("Show the floating Camera Viewfinder window while in Full Camera Operator Mode.");

      ImGui::SetNextItemWidth(130.0F);
      ImGui::SliderFloat("Dutch Roll", &op_state_.dutch_roll_deg, -45.0F,
                         45.0F, "%+.1f deg");
      ui_tooltip("Tilt camera horizon (-45 to +45 deg) for Dutch Angle shots. Reset anytime or press Ctrl+Shift+F12.");
      ImGui::SameLine();
      if (ImGui::SmallButton("0 deg##ResetRoll")) {
        op_state_.dutch_roll_deg = 0.0F;
      }

      ImGui::SetNextItemWidth(185.0F);
      ImGui::InputTextWithHint("##CustomSetupName",
                               "Custom setup name (optional)...",
                               custom_profile_name_buf_,
                               sizeof(custom_profile_name_buf_));
      ui_tooltip("Optional custom setup name (e.g. 'Whiterun Tavern Scene') before saving your locked cameras.");
      ImGui::SameLine();
      if (ImGui::Button("Save Rig Setup")) {
        (void)save_active_profile_as_custom();
      }
      ui_tooltip("Save all 1-4 camera rigs, labels, offsets, and focal lengths to a reusable custom profile JSON.");
    }

    // 4. Cinematic Shot Library (31+ Shots) — underneath Camera Blocking
    ImGui::Separator();
    {
      char shot_hdr[128]{};
      std::snprintf(shot_hdr, sizeof(shot_hdr),
                    dev_scenario_armed_
                        ? "Cinematic Shot Library (%zu Shots) [ARMED]###ShotLibHdr"
                        : "Cinematic Shot Library (%zu Shots)###ShotLibHdr",
                    shot_library_.size());
      if (ImGui::CollapsingHeader(shot_hdr)) {
        static constexpr std::array<const char *, 6> kCatLabels = {
            "All", "Scale", "Moves", "Lens", "POV & Special", "Multi-Cam"};
        static constexpr std::array<const char *, 6> kCatKeys = {
            "", "scale", "moves", "lens", "special", "multicam"};
        for (int c_idx = 0; c_idx < 6; ++c_idx) {
          if (c_idx > 0) {
            ImGui::SameLine();
          }
          const bool cat_active = (shot_cat_filter_ == c_idx);
          if (cat_active) {
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  ImVec4(0.18F, 0.45F, 0.72F, 1.0F));
          }
          if (ImGui::SmallButton(kCatLabels[static_cast<std::size_t>(c_idx)])) {
            shot_cat_filter_ = c_idx;
          }
          if (cat_active) {
            ImGui::PopStyleColor();
          }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Reload##ShotLib")) {
          shot_library_ = load_shot_library(profiles_dir_ / "shots");
          selected_shot_index_ = shot_library_.empty() ? -1 : 0;
        }
        ui_tooltip("Rescan Data\\SKSE\\Plugins\\SkyrimCinema\\profiles\\shots\\*.json without restarting Skyrim.");

        if (shot_library_.empty()) {
          ImGui::TextDisabled(
              "No shot JSONs found in SkyrimCinema\\profiles\\shots\\.");
        } else {
          if (ImGui::BeginChild("ShotLibList", ImVec2(0.0F, 138.0F), true)) {
            const char *filter_key =
                kCatKeys[static_cast<std::size_t>(std::clamp(shot_cat_filter_, 0, 5))];
            for (int s_idx = 0; s_idx < static_cast<int>(shot_library_.size());
                 ++s_idx) {
              const auto &sh = shot_library_[static_cast<std::size_t>(s_idx)];
              if (filter_key[0] != '\0' && sh.category != filter_key) {
                continue;
              }
              std::string badge;
              if (sh.player_pov_free) {
                badge = (sh.initial_pov == "first_person") ? "[1ST-P POV]"
                                                           : "[POV FREE]";
              } else if (sh.rig_motion == "panorama_360") {
                badge = "[360 PAN]";
              } else if (sh.rig_motion == "whip_pan") {
                badge = "[WHIP PAN]";
              } else if (std::abs(sh.initial_roll_deg) > 0.5F) {
                badge = "[DUTCH]";
              } else if (sh.category == "multicam") {
                badge = "[MULTI]";
              } else if (sh.initial_focal_length_mm >= kMinFocalLengthMm) {
                badge = "[" +
                        std::to_string(
                            static_cast<int>(sh.initial_focal_length_mm + 0.5F)) +
                        "mm]";
              } else {
                badge = "[SHOT]";
              }
              const std::string row_label =
                  badge + "  " + sh.name + "##ShotItem_" + std::to_string(s_idx);
              const bool is_sel = (selected_shot_index_ == s_idx);
              if (ImGui::Selectable(row_label.c_str(), is_sel)) {
                selected_shot_index_ = s_idx;
              }
              if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
                selected_shot_index_ = s_idx;
                apply_scenario_settings(sh, false);
              }
            }
          }
          ImGui::EndChild();

          if (selected_shot_index_ >= 0 &&
              selected_shot_index_ < static_cast<int>(shot_library_.size())) {
            const auto &sel_shot =
                shot_library_[static_cast<std::size_t>(selected_shot_index_)];
            if (!sel_shot.description.empty()) {
              ImGui::TextWrapped("%s", sel_shot.description.c_str());
            }
            const char *mode_txt =
                sel_shot.player_pov_free
                    ? "Player POV Free"
                    : (sel_shot.walkable_follow ? "3rd Follow" : "Free 3D Rig");
            ImGui::TextDisabled(
                "Cat: %s  |  Mode: %s  |  Keyframes: %zu  |  Slate: %s",
                sel_shot.category.c_str(), mode_txt, sel_shot.keyframes.size(),
                sel_shot.lower_third_text.c_str());
            ImGui::BeginDisabled(is_recording);
            if (ImGui::Button("Load Shot##ShotLib")) {
              apply_scenario_settings(sel_shot, false);
            }
            ui_tooltip("Apply this shot's camera mode, rig offset, lens optics, and lower-third slate immediately for free manual shooting.");
            ImGui::SameLine();
            if (ImGui::Button("Arm Move on Rec##ShotLib")) {
              apply_scenario_settings(sel_shot, true);
            }
            ui_tooltip("Load this shot AND arm its timed keyframes/transitions to execute automatically when you press Start Recording (Shift+F6).");
            ImGui::SameLine();
            if (ImGui::Button("Edit Keys##ShotLib")) {
              load_keyframes_into_authoring(sel_shot);
            }
            ui_tooltip("Load this shot's keyframes into the Keyframe Choreography Studio below to customize, scrub, or save a variation.");
            ImGui::EndDisabled();
            if (dev_scenario_armed_) {
              ImGui::SameLine();
              if (ImGui::Button("Disarm Move##ShotLib")) {
                dev_scenario_armed_ = false;
                dev_scenario_applied_ = false;
                status_banner_ = "Shot motion keyframes disarmed.";
              }
              ui_tooltip("Cancel the armed automated keyframe choreography while keeping your current framing and lens settings.");
            }
          }
        }
      }
    }

    // 5. Phase 4 Keyframe Choreography Studio — underneath Shot Library
    {
      char kf_hdr[128]{};
      std::snprintf(kf_hdr, sizeof(kf_hdr),
                    "Keyframe Choreography Studio (%zu Keys)###KfStudioHdr",
                    authored_keyframes_.size());
      if (ImGui::CollapsingHeader(kf_hdr)) {
        ImGui::BeginDisabled(is_recording);
        if (ImGui::Button("+ Capture Key##KfStudio")) {
          capture_current_as_keyframe();
        }
        ui_tooltip("Capture current camera offset, focal length, Focus Pull, f-Stop, Dutch Roll, and slot into a timed keyframe.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(78.0F);
        ImGui::DragFloat("Time (s)##KfTime", &kf_next_time_sec_, 0.25F, 0.0F,
                         120.0F, "%.2fs");
        ImGui::SameLine();
        static constexpr const char *kEaseNames[] = {
            "Smoothstep", "Linear", "Ease In/Out", "Whip Snap", "Hold"};
        ImGui::SetNextItemWidth(105.0F);
        ImGui::Combo("Ease##KfEase", &kf_easing_idx_, kEaseNames, 5);
        ImGui::SameLine();
        static constexpr const char *kPovNames[] = {
            "Keep POV", "Snap 1st-P", "Snap 3rd-P"};
        ImGui::SetNextItemWidth(100.0F);
        ImGui::Combo("POV##KfPov", &kf_pov_snap_idx_, kPovNames, 3);

        if (!authored_keyframes_.empty()) {
          if (ImGui::BeginTable("AuthoredKfTable", 7,
                                ImGuiTableFlags_Borders |
                                    ImGuiTableFlags_RowBg |
                                    ImGuiTableFlags_ScrollY,
                                ImVec2(0.0F, 118.0F))) {
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 54.0F);
            ImGui::TableSetupColumn("Lens", ImGuiTableColumnFlags_WidthFixed, 50.0F);
            ImGui::TableSetupColumn("Focus/f#", ImGuiTableColumnFlags_WidthFixed, 86.0F);
            ImGui::TableSetupColumn("Roll", ImGuiTableColumnFlags_WidthFixed, 52.0F);
            ImGui::TableSetupColumn("Ease", ImGuiTableColumnFlags_WidthFixed, 76.0F);
            ImGui::TableSetupColumn("Cam/POV", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Act", ImGuiTableColumnFlags_WidthFixed, 38.0F);
            ImGui::TableHeadersRow();

            int delete_idx = -1;
            for (int k_idx = 0;
                 k_idx < static_cast<int>(authored_keyframes_.size());
                 ++k_idx) {
              const auto &kf =
                  authored_keyframes_[static_cast<std::size_t>(k_idx)];
              ImGui::PushID(k_idx);
              ImGui::TableNextRow();
              ImGui::TableSetColumnIndex(0);
              char t_lbl[32]{};
              std::snprintf(t_lbl, sizeof(t_lbl), "%.2fs##KfRow", kf.time_sec);
              if (ImGui::Selectable(t_lbl, false,
                                    ImGuiSelectableFlags_AllowOverlap)) {
                kf_preview_scrub_sec_ = static_cast<float>(kf.time_sec);
                if (has_authored_kf_baseline_ && !current.rigs.empty()) {
                  const DevScenario preview_sc = build_authored_shot_scenario();
                  int next_r = std::clamp(selected_rig_, 0,
                                          static_cast<int>(current.rigs.size()) - 1);
                  evaluate_dev_scenario_at(
                      preview_sc, kf.time_sec, authored_kf_baseline_,
                      current.rigs[static_cast<std::size_t>(next_r)],
                      op_state_.lens, next_r);
                  op_state_.dutch_roll_deg = std::clamp(
                      current.rigs[static_cast<std::size_t>(next_r)]
                          .rotation_degrees.y,
                      -45.0F, 45.0F);
                }
              }
              ImGui::TableSetColumnIndex(1);
              ImGui::Text("%.0fmm", static_cast<double>(kf.focal_length_mm));
              ImGui::TableSetColumnIndex(2);
              ImGui::Text("%.0fu f/%.1f",
                          static_cast<double>(kf.focus_distance),
                          static_cast<double>(kf.f_stop));
              ImGui::TableSetColumnIndex(3);
              ImGui::Text("%+.0f", static_cast<double>(kf.roll_deg));
              ImGui::TableSetColumnIndex(4);
              ImGui::TextUnformatted(keyframe_easing_to_string(kf.easing));
              ImGui::TableSetColumnIndex(5);
              ImGui::Text("Cam %d %s", kf.switch_rig_index + 1,
                          kf.pov_snap.empty() ? "" : kf.pov_snap.c_str());
              ImGui::TableSetColumnIndex(6);
              if (ImGui::SmallButton("Del")) {
                delete_idx = k_idx;
              }
              ImGui::PopID();
            }
            if (delete_idx >= 0) {
              authored_keyframes_.erase(authored_keyframes_.begin() + delete_idx);
              if (authored_keyframes_.empty()) {
                has_authored_kf_baseline_ = false;
                kf_next_time_sec_ = 0.0F;
              }
            }
            ImGui::EndTable();
          }

          if (authored_keyframes_.size() >= 2U && has_authored_kf_baseline_ &&
              !current.rigs.empty()) {
            const float max_t = std::max(
                0.1F, static_cast<float>(authored_keyframes_.back().time_sec));
            ImGui::SetNextItemWidth(220.0F);
            if (ImGui::SliderFloat("Live Scrub Preview##KfScrub",
                                   &kf_preview_scrub_sec_, 0.0F, max_t,
                                   "%.2fs")) {
              const DevScenario preview_sc = build_authored_shot_scenario();
              int next_r = std::clamp(selected_rig_, 0,
                                      static_cast<int>(current.rigs.size()) - 1);
              std::string snap;
              evaluate_dev_scenario_at(
                  preview_sc, static_cast<double>(kf_preview_scrub_sec_),
                  authored_kf_baseline_,
                  current.rigs[static_cast<std::size_t>(next_r)],
                  op_state_.lens, next_r, &snap);
              selected_rig_ =
                  std::clamp(next_r, 0, static_cast<int>(current.rigs.size()) - 1);
              op_state_.dutch_roll_deg = std::clamp(
                  current.rigs[static_cast<std::size_t>(selected_rig_)]
                      .rotation_degrees.y,
                  -45.0F, 45.0F);
            }
            ui_tooltip("Scrub smoothly across your authored keyframes to preview camera position, lens zoom, focus pull, and Dutch roll live.");
          }
        }

        ImGui::SetNextItemWidth(175.0F);
        ImGui::InputTextWithHint("##CustomShotName", "Shot name to save...",
                                 custom_shot_name_buf_,
                                 sizeof(custom_shot_name_buf_));
        ImGui::SameLine();
        static constexpr const char *kCatUiNames[] = {
            "Scale", "Moves", "Lens", "POV & Special", "Multi-Cam"};
        ImGui::SetNextItemWidth(115.0F);
        ImGui::Combo("Cat##KfCat", &kf_category_idx_, kCatUiNames, 5);

        ImGui::BeginDisabled(authored_keyframes_.empty());
        if (ImGui::Button("Arm on Rec##KfStudio")) {
          const DevScenario built = build_authored_shot_scenario();
          apply_scenario_settings(built, true);
        }
        ui_tooltip("Arm these keyframes immediately so pressing Shift+F6 executes the choreography live.");
        ImGui::SameLine();
        if (ImGui::Button("Save to Library##KfStudio")) {
          (void)save_authored_shot_to_library();
        }
        ui_tooltip("Save this custom keyframed shot atomically to profiles\\shots\\custom_*.json so it appears in the Cinematic Shot Library.");
        ImGui::SameLine();
        if (ImGui::Button("Clear##KfStudio")) {
          authored_keyframes_.clear();
          has_authored_kf_baseline_ = false;
          kf_next_time_sec_ = 0.0F;
          kf_preview_scrub_sec_ = 0.0F;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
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

    render_record_live_monitor(current.rigs);
  };

  auto draw_takes_pane = [&]() {
    render_storage_gauge();
    ImGui::Separator();
    ImGui::Text("Recorded Takes & Stills (%zu):", takes_.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Edit (NLE) ->##GoEdit")) {
      pending_tab_select_ = 1;
    }
    ui_tooltip("Jump directly to the Edit (NLE) workspace to assemble and cut your takes on Timeline V1/A1.");
    const float tbl_h = std::max(180.0F, ImGui::GetContentRegionAvail().y - 6.0F);
    if (ImGui::BeginTable("TakesTable", 5,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_ScrollY,
                          ImVec2(0.0F, tbl_h))) {
      ImGui::TableSetupColumn("ID");
      ImGui::TableSetupColumn("Dur / Res");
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
        ImGui::Text("%s%s%s", take.is_still_image ? "[IMG] " : "",
                    take.id.c_str(),
                    (!take.is_still_image && !take.label.empty())
                        ? (" (" + take.label + ")").c_str()
                        : "");
        ImGui::TableSetColumnIndex(1);
        if (take.is_still_image) {
          ImGui::Text("%dx%d", take.video_width, take.video_height);
        } else {
          ImGui::TextUnformatted(
              format_timecode(Timestamp{static_cast<std::int64_t>(std::llround(
                                  take.duration_seconds * 1'000'000.0))})
                  .c_str());
        }
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(format_bytes_human(take.byte_size).c_str());
        ImGui::TableSetColumnIndex(3);
        const bool is_partial =
            take.status.find("PARTIAL") != std::string::npos;
        const ImVec4 st_col =
            take.is_still_image
                ? ImVec4(0.45F, 0.85F, 0.98F, 1.0F)
                : (is_partial ? ImVec4(1.0F, 0.35F, 0.35F, 1.0F)
                              : ImVec4(0.45F, 0.88F, 0.50F, 1.0F));
        ImGui::TextColored(st_col, "%s",
                           take.is_still_image
                               ? "IMG"
                               : (is_partial ? "PARTIAL" : "OK"));
        ImGui::TableSetColumnIndex(4);
        if (ImGui::SmallButton("Src")) {
          select_source_take(t_idx);
          preview_sequence_mode_ = false;
          status_banner_ = "Loaded '" + take.id + "' in Source Monitor.";
        }
        ui_tooltip("Load this take or [IMG] still into the NLE Source Monitor for preview and Mark In/Out cutting.");
        ImGui::SameLine();
        if (ImGui::SmallButton("+TL")) {
          insert_take_at(t_idx, sequence_.clips().size(), true);
        }
        ui_tooltip("Append this take (or a 4.0s clip for [IMG] stills) onto the end of Timeline V1.");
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
          ui_tooltip("Confirm permanent deletion from disk and removal from Timeline V1.");
          ImGui::SameLine();
          if (ImGui::SmallButton("No")) {
            pending_delete_take_id_.clear();
          }
          ui_tooltip("Cancel deletion.");
        } else {
          if (ImGui::SmallButton("Del")) {
            pending_delete_take_id_ = take.id;
            renaming_take_id_.clear();
          }
          ui_tooltip("Delete this take/still from disk (prompts for confirmation first).");
        }
        ImGui::PopID();
      }
      ImGui::EndTable();
    }
  };

  if (record_show_takes_pane_) {
    // Two-Column Body: Camera Studio (Left, scrollable) | Storage & Recorded Takes (Right)
    if (ImGui::BeginTable("RecordSplit", 2,
                          ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_BordersInnerV)) {
      ImGui::TableSetupColumn("Camera", ImGuiTableColumnFlags_WidthStretch,
                              0.55F);
      ImGui::TableSetupColumn("Takes", ImGuiTableColumnFlags_WidthStretch,
                              0.45F);
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      if (ImGui::BeginChild("RecordStudioScroll", ImVec2(0.0F, 0.0F), false)) {
        draw_camera_studio();
      }
      ImGui::EndChild();
      ImGui::TableSetColumnIndex(1);
      draw_takes_pane();
      ImGui::EndTable();
    }
  } else {
    if (ImGui::BeginChild("RecordStudioScrollCompact", ImVec2(0.0F, 0.0F),
                          false)) {
      draw_camera_studio();
    }
    ImGui::EndChild();
  }
}

// -------------------------------------------------------------------------
// Tab 2: True 3-Pane Graphical Video NLE
// -------------------------------------------------------------------------

void DirectorUI::render_media_bin(float pane_height) {
  if (!ImGui::BeginChild("NleMediaBin", ImVec2(0.0F, pane_height), true,
                         ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoScrollWithMouse)) {
    ImGui::EndChild();
    return;
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float btn_pad_w = style.FramePadding.x * 2.0F;
  const float spacing_x = style.ItemSpacing.x;
  const float refresh_w = ImGui::CalcTextSize("Refresh").x + btn_pad_w;
  const float folder_w = ImGui::CalcTextSize("Folder").x + btn_pad_w;
  const float top_btns_w = refresh_w + folder_w + spacing_x * 2.0F;
  const float avail_top_w = ImGui::GetContentRegionAvail().x;

  ImGui::TextDisabled("MEDIA BIN (%zu)", takes_.size() + 1U);
  if (avail_top_w - top_btns_w >= 95.0F) {
    ImGui::SetNextItemWidth(avail_top_w - top_btns_w);
    ImGui::InputTextWithHint("##MediaFilter", "Filter takes...",
                             media_filter_buf_, sizeof(media_filter_buf_));
    ui_tooltip("Filter recorded takes and [IMG] screenshots by ID or label.");
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
      scan_takes_directory();
      refresh_storage_status();
    }
    ui_tooltip("Rescan Takes Folder and Screenshots Folder for new captures.");
    ImGui::SameLine();
    if (ImGui::Button("Folder")) {
      open_takes_folder();
    }
    ui_tooltip("Open your Recorded Takes folder in Windows Explorer.");
  } else {
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##MediaFilter", "Filter takes...",
                             media_filter_buf_, sizeof(media_filter_buf_));
    ui_tooltip("Filter recorded takes and [IMG] screenshots by ID or label.");
    if (ImGui::Button("Refresh")) {
      scan_takes_directory();
      refresh_storage_status();
    }
    ui_tooltip("Rescan Takes Folder and Screenshots Folder for new captures.");
    ImGui::SameLine();
    if (ImGui::Button("Folder")) {
      open_takes_folder();
    }
    ui_tooltip("Open your Recorded Takes folder in Windows Explorer.");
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
      if (ImGui::BeginChild("ConfirmDeleteTakeBox",
                            ImVec2(0.0F, ref_clips > 0 ? 74.0F : 56.0F),
                            true)) {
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
      const float save_w = ImGui::CalcTextSize("Save").x + btn_pad_w;
      const float cancel_w = ImGui::CalcTextSize("Cancel").x + btn_pad_w;
      const float ren_btns_w = save_w + cancel_w + spacing_x * 2.0F;
      const float ren_avail = ImGui::GetContentRegionAvail().x;
      ImGui::SetNextItemWidth(std::max(80.0F, ren_avail - ren_btns_w));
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

  const float plus_w = ImGui::CalcTextSize("+").x + btn_pad_w;
  const float ren_w = ImGui::CalcTextSize("Ren").x + btn_pad_w;
  const float del_w = ImGui::CalcTextSize("Del").x + btn_pad_w;
  const float actions_col_w =
      std::max(96.0F, plus_w + ren_w + del_w + spacing_x * 2.0F + 8.0F);

  const std::string filter_lower = to_lower_copy(media_filter_buf_);
  if (ImGui::BeginTable(
          "MediaBinTable", 2,
          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
              ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp,
          ImVec2(0.0F, 0.0F))) {
    ImGui::TableSetupColumn("Clip", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed,
                            actions_col_w);

    auto draw_media_row = [&](int idx, const std::string &id,
                              const std::string &label, double dur_sec,
                              std::uint64_t byte_size, const char *badge) {
      const std::string display = id + (label.empty() ? "" : " - " + label);
      if (!filter_lower.empty() &&
          to_lower_copy(display).find(filter_lower) == std::string::npos) {
        return;
      }
      ImGui::PushID(idx + 100);
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      const ImVec4 col = clip_accent_color(id);
      ImGui::ColorButton("##Swatch", col,
                         ImGuiColorEditFlags_NoTooltip |
                             ImGuiColorEditFlags_NoPicker,
                         ImVec2(8.0F, 16.0F));
      ImGui::SameLine();
      const bool selected = (idx == selected_source_take_);
      if (ImGui::Selectable(display.c_str(), selected,
                            ImGuiSelectableFlags_None,
                            ImVec2(0.0F, 0.0F))) {
        select_source_take(idx);
        preview_sequence_mode_ = false;
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s\n%s | %s", display.c_str(),
                          format_timecode(Timestamp{static_cast<std::int64_t>(
                                              std::llround(dur_sec * 1'000'000.0))})
                              .c_str(),
                          badge);
      }
      if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        const int payload_idx = idx;
        ImGui::SetDragDropPayload("SC_MEDIA_TAKE", &payload_idx,
                                  sizeof(payload_idx));
        ImGui::Text("Insert %s (%s)", display.c_str(), badge);
        ImGui::EndDragDropSource();
      }
      if (idx >= 0) {
        ImGui::TextDisabled(
            "  %s | %s | %s",
            format_timecode(Timestamp{static_cast<std::int64_t>(
                                std::llround(dur_sec * 1'000'000.0))})
                .c_str(),
            badge, format_bytes_human(byte_size).c_str());
      } else {
        ImGui::TextDisabled(
            "  %s | %s",
            format_timecode(Timestamp{static_cast<std::int64_t>(
                                std::llround(dur_sec * 1'000'000.0))})
                .c_str(),
            badge);
      }

      ImGui::TableSetColumnIndex(1);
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
      ImGui::PopID();
    };

    for (int t_idx = static_cast<int>(takes_.size()) - 1; t_idx >= 0; --t_idx) {
      const auto &t = takes_[static_cast<std::size_t>(t_idx)];
      const std::string badge =
          t.is_still_image
              ? ("IMG " + std::to_string(t.video_width) + "x" +
                 std::to_string(t.video_height))
              : (t.has_video ? ("MP4 " + std::to_string(t.video_height) + "p" +
                                (t.has_audio ? "+AAC" : ""))
                             : std::string{"Manifest"});
      draw_media_row(t_idx, t.id, t.label, t.duration_seconds, t.byte_size,
                     badge.c_str());
    }
    draw_media_row(-1, "demo-take-01", "Synthetic 60s", 60.0, 0ULL, "Built-in");

    ImGui::EndTable();
  }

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

  draw_framing_guides(dl, p0, p1, show_safe_guides_, show_thirds_guide_,
                      show_golden_guide_, golden_guide_rotation_);
  if (show_title_preview_ && !settings_.export_config.title_text.empty()) {
    const auto &ec = settings_.export_config;
    const float cw = p1.x - p0.x;
    const float ch = p1.y - p0.y;
    if (cw > 80.0F && ch > 60.0F) {
      float vis_alpha = 1.0F;
      if (preview_sequence_mode_) {
        const double t_sec =
            static_cast<double>(sequence_transport_.playhead().count()) /
            1'000'000.0;
        const double t0 = std::max(0.0, static_cast<double>(ec.title_start_sec));
        const double t1 = t0 + static_cast<double>(ec.title_duration_sec);
        if (t_sec < t0 || t_sec > t1) {
          vis_alpha = 0.32F;
        }
      }
      ImFont *font = ImGui::GetFont();
      const float head_px = std::clamp(
          (ch / 240.0F) * 7.0F * std::clamp(ec.title_scale, 0.6F, 2.0F),
          10.0F, 34.0F);
      const float sub_px = std::max(8.5F, head_px * 0.68F);
      const ImVec2 h_sz =
          font->CalcTextSizeA(head_px, cw * 0.85F, 0.0F,
                              ec.title_text.c_str(),
                              ec.title_text.c_str() + ec.title_text.size());
      const bool has_sub = !ec.title_subtitle.empty();
      const ImVec2 s_sz =
          has_sub
              ? font->CalcTextSizeA(
                    sub_px, cw * 0.85F, 0.0F, ec.title_subtitle.c_str(),
                    ec.title_subtitle.c_str() + ec.title_subtitle.size())
              : ImVec2(0.0F, 0.0F);
      const float lt_pad_x = head_px * 0.85F;
      const float lt_pad_y = head_px * 0.55F;
      const float gap = has_sub ? std::max(2.0F, head_px * 0.20F) : 0.0F;
      const float bar_w =
          (ec.title_accent_theme == 3) ? 0.0F : std::max(3.0F, head_px * 0.28F);
      const float bw = std::min(cw - 8.0F,
                                bar_w + lt_pad_x * 2.0F +
                                    std::max(h_sz.x, s_sz.x));
      const float bh = std::min(ch - 8.0F,
                                lt_pad_y * 2.0F + h_sz.y + gap +
                                    (has_sub ? s_sz.y : 0.0F));
      const float mx = ec.title_safe_margin ? (cw * 0.10F) : (cw * 0.0417F);
      const float my = ec.title_safe_margin ? (ch * 0.10F) : (ch * 0.0556F);
      const int pos = std::clamp(ec.title_position, 0, 8);

      float bx = p0.x + mx;
      if (pos == 1 || pos == 2 || pos == 7) {
        bx = p0.x + (cw - bw) * 0.5F;
      } else if (pos == 3 || pos == 5 || pos == 8) {
        bx = p1.x - mx - bw;
      }
      float by = p1.y - my - bh;
      if (pos == 2 || pos == 4 || pos == 5) {
        by = p0.y + my;
      } else if (pos == 6 || pos == 7 || pos == 8) {
        by = p0.y + (ch - bh) * 0.5F;
      }
      bx += (std::clamp(ec.title_offset_x_pct, -45.0F, 45.0F) / 100.0F) * cw;
      by += (std::clamp(ec.title_offset_y_pct, -45.0F, 45.0F) / 100.0F) * ch;
      bx = std::clamp(bx, p0.x, std::max(p0.x, p1.x - bw));
      by = std::clamp(by, p0.y, std::max(p0.y, p1.y - bh));

      const int bg_a = static_cast<int>(std::lround(
          255.0F * std::clamp(ec.title_box_opacity, 0.0F, 1.0F) * vis_alpha));
      if (bg_a > 2) {
        dl->AddRectFilled(ImVec2(bx + bar_w, by), ImVec2(bx + bw, by + bh),
                          IM_COL32(16, 20, 28, bg_a), 2.0F);
      }
      if (bar_w > 0.5F) {
        const int acc_a = static_cast<int>(std::lround(235.0F * vis_alpha));
        ImU32 acc_col = IM_COL32(224, 178, 72, acc_a);
        if (ec.title_accent_theme == 1) {
          acc_col = IM_COL32(88, 178, 240, acc_a);
        } else if (ec.title_accent_theme == 2) {
          acc_col = IM_COL32(232, 74, 68, acc_a);
        }
        dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bar_w, by + bh), acc_col);
      }
      const int fg_a = static_cast<int>(std::lround(245.0F * vis_alpha));
      const float tx = bx + bar_w + lt_pad_x;
      const float ty = by + lt_pad_y;
      dl->AddText(font, head_px, ImVec2(tx + 1.0F, ty + 1.0F),
                  IM_COL32(8, 10, 14, static_cast<int>(165.0F * vis_alpha)),
                  ec.title_text.c_str());
      dl->AddText(font, head_px, ImVec2(tx, ty), IM_COL32(245, 242, 232, fg_a),
                  ec.title_text.c_str());
      if (has_sub) {
        const float sty = ty + h_sz.y + gap;
        dl->AddText(font, sub_px, ImVec2(tx + 1.0F, sty + 1.0F),
                    IM_COL32(8, 10, 14, static_cast<int>(165.0F * vis_alpha)),
                    ec.title_subtitle.c_str());
        dl->AddText(font, sub_px, ImVec2(tx, sty),
                    IM_COL32(205, 212, 224, static_cast<int>(232.0F * vis_alpha)),
                    ec.title_subtitle.c_str());
      }
    }
  }
  dl->AddRect(p0, p1, IM_COL32(95, 110, 135, 200), 0.0F, 0, 1.5F);
  dl->PopClipRect();
}

void DirectorUI::render_video_monitor_pane(float pane_height,
                                           bool allow_popout_btn) {
  if (!ImGui::BeginChild("NleVideoMonitor", ImVec2(0.0F, pane_height), true,
                         ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoScrollWithMouse)) {
    ImGui::EndChild();
    return;
  }
  int mode = preview_sequence_mode_ ? 1 : 0;
  if (ImGui::RadioButton("Source", &mode, 0)) {
    preview_sequence_mode_ = false;
  }
  ui_tooltip("Preview the selected raw take or [IMG] still from the Media Bin with Mark In/Out cutting.");
  ImGui::SameLine();
  if (ImGui::RadioButton("Program (Timeline)", &mode, 1)) {
    preview_sequence_mode_ = true;
  }
  ui_tooltip("Preview the edited V1/A1 Timeline sequence with transitions and speed ramps.");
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
  ImGui::SetNextItemWidth(80.0F);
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
  if (allow_popout_btn) {
    ImGui::SameLine();
    if (ImGui::SmallButton(popout_monitor_ ? "Dock Monitor" : "Pop-Out")) {
      popout_monitor_ = !popout_monitor_;
    }
    ui_tooltip("Detach the NLE Video Monitor into an independent movable/resizable window.");
    ImGui::SameLine();
    if (ImGui::SmallButton("S")) {
      monitor_size_preset_ = 0;
    }
    ui_tooltip("Compact monitor size.");
    ImGui::SameLine();
    if (ImGui::SmallButton("M")) {
      monitor_size_preset_ = 1;
    }
    ui_tooltip("Medium monitor size.");
    ImGui::SameLine();
    if (ImGui::SmallButton("L")) {
      monitor_size_preset_ = 2;
    }
    ui_tooltip("Large monitor size.");
  }

  ImGui::Checkbox("Safe Guides", &show_safe_guides_);
  ui_tooltip("Show 5% Action Safe and 10% Title Safe margin guides.");
  ImGui::SameLine();
  ImGui::Checkbox("Thirds", &show_thirds_guide_);
  ui_tooltip("Show Rule-of-Thirds grid lines and intersection power points.");
  ImGui::SameLine();
  ImGui::Checkbox("Golden", &show_golden_guide_);
  ui_tooltip("Show Golden Ratio (Phi 1.618) grid lines and Golden Spiral guide.");
  ImGui::SameLine();
  {
    char rot_lbl[24]{};
    std::snprintf(rot_lbl, sizeof(rot_lbl), "Rot %d##NleMon",
                  (golden_guide_rotation_ % 4) * 90);
    if (ImGui::SmallButton(rot_lbl)) {
      show_golden_guide_ = true;
      golden_guide_rotation_ = (golden_guide_rotation_ + 1) % 4;
    }
    ui_tooltip("Rotate the Golden Ratio spiral 90 degrees clockwise on each click (0 / 90 / 180 / 270 deg).");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Screenshot##NleMon")) {
    capture_nle_monitor_screenshot();
  }
  ui_tooltip("Save the current decoded Video Monitor frame as a PNG still (screencapture-NNN.png) into Screenshots Folder.");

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
  ui_tooltip("Jump playhead to start (Home).");
  ImGui::SameLine();
  if (ImGui::Button("J")) {
    active.press_j(k_held);
  }
  ui_tooltip("Reverse shuttle (tap repeatedly for faster reverse, or hold K+J for slow -1 frame step).");
  ImGui::SameLine();
  if (ImGui::Button("K")) {
    active.press_k();
  }
  ui_tooltip("Pause shuttle playback.");
  ImGui::SameLine();
  if (ImGui::Button("L")) {
    active.press_l(k_held);
  }
  ui_tooltip("Forward shuttle (tap repeatedly for 2x/4x speed, or hold K+L for slow +1 frame step).");
  ImGui::SameLine();
  if (ImGui::Button("-1F")) {
    active.step_frames(-1, fps);
  }
  ui_tooltip("Step backward 1 frame (Left Arrow).");
  ImGui::SameLine();
  if (ImGui::Button("+1F")) {
    active.step_frames(1, fps);
  }
  ui_tooltip("Step forward 1 frame (Right Arrow).");
  ImGui::SameLine();
  if (ImGui::Button("Space")) {
    active.toggle_play_pause();
  }
  ui_tooltip("Toggle 1x forward playback with live WASAPI Monitor Audio (Space).");
  ImGui::SameLine();
  if (ImGui::Button(">>|")) {
    active.press_k();
    active.seek(active.duration());
  }
  ui_tooltip("Jump playhead to end (End).");
  if (!preview_sequence_mode_) {
    ImGui::SameLine();
    if (ImGui::Button("I")) {
      source_transport_.mark_in();
    }
    ui_tooltip("Set Source Mark In at current playhead (I).");
    ImGui::SameLine();
    if (ImGui::Button("O")) {
      source_transport_.mark_out();
    }
    ui_tooltip("Set Source Mark Out at current playhead (O).");
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68F, 0.48F, 0.14F, 1.0F));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(0.84F, 0.62F, 0.22F, 1.0F));
    if (ImGui::Button("A: Cut & Continue")) {
      append_cut_and_continue();
    }
    ImGui::PopStyleColor(2);
    ui_tooltip("Append [In .. Playhead] on the selected Camera to Timeline V1 and advance In to Playhead so you can switch cameras and keep cutting.");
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
  ui_tooltip("Razor-split the clip under the Timeline playhead into two independent cuts (C).");
  ImGui::SameLine();
  if (ImGui::Button("Dup")) {
    duplicate_selected_clip();
  }
  ui_tooltip("Duplicate the selected timeline clip immediately after itself (Ctrl+D).");
  ImGui::SameLine();
  if (ImGui::Button("Del")) {
    delete_selected_clip();
  }
  ui_tooltip("Remove the selected clip from Timeline V1 without deleting source media on disk (Delete).");
  ImGui::SameLine();
  ImGui::BeginDisabled(undo_stack_.empty());
  if (ImGui::Button("Undo")) {
    undo_edit();
  }
  ImGui::EndDisabled();
  ui_tooltip("Undo last timeline edit (Ctrl+Z).");
  ImGui::SameLine();
  ImGui::BeginDisabled(redo_stack_.empty());
  if (ImGui::Button("Redo")) {
    redo_edit();
  }
  ImGui::EndDisabled();
  ui_tooltip("Redo last undone timeline edit (Ctrl+Y).");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110.0F);
  ImGui::SliderFloat("Zoom", &timeline_zoom_px_per_sec_, 20.0F, 240.0F,
                     "%.0f px/s");
  ui_tooltip("Horizontal Timeline magnification in pixels per second ([ / ] or Ctrl++/-).");
  ImGui::SameLine();
  ImGui::Checkbox("Snap", &timeline_snap_);
  ui_tooltip("Snap playhead scrubbing near cut boundaries.");
  ImGui::SameLine();
  if (ImGui::Button("Save Proj")) {
    save_project_file();
  }
  ui_tooltip("Save Timeline sequence, cuts, transitions, and camera assignments to .scproj.json.");
  ImGui::SameLine();
  if (ImGui::Button("Load Proj")) {
    load_project_file();
  }
  ui_tooltip("Load a saved .scproj.json project onto Timeline V1.");
  ImGui::SameLine();
  ImGui::BeginDisabled(sequence_.clips().empty());
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14F, 0.50F, 0.30F, 1.0F));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                        ImVec4(0.18F, 0.64F, 0.38F, 1.0F));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                        ImVec4(0.11F, 0.40F, 0.24F, 1.0F));
  if (ImGui::Button("Proceed to Export ->##GoExport")) {
    pending_tab_select_ = 2;
  }
  ImGui::PopStyleColor(3);
  ImGui::EndDisabled();
  ui_tooltip("Move straight to the Export tab to add Master Fades, Lower-Third Titles, and render your finished MP4.");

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
  bool should_push_undo = false;
  std::string selected_cam = clip.camera_id;

  ImGui::SetNextItemWidth(160.0F);
  if (ImGui::DragFloat2("In/Out", trim_range, 0.1F, 0.0F, max_s, "%.2fs")) {
    trim_changed = true;
  }
  ui_tooltip("Non-destructive Source In and Source Out timestamps (seconds) for the selected clip.");
  if (ImGui::IsItemActivated()) {
    should_push_undo = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110.0F);
  if (ImGui::BeginCombo("Cam", selected_cam.c_str())) {
    if (const CameraProfile *prof = active_profile()) {
      for (const auto &rig : prof->rigs) {
        const bool is_cur = (rig.id == selected_cam);
        if (ImGui::Selectable(rig.id.c_str(), is_cur)) {
          selected_cam = rig.id;
          props_changed = true;
          should_push_undo = true;
        }
        if (is_cur) {
          ImGui::SetItemDefaultFocus();
        }
      }
    }
    ImGui::EndCombo();
  }
  ui_tooltip("Assign which Camera Rig angle renders for this clip.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0F);
  if (ImGui::SliderFloat("Spd", &speed, 0.25F, 4.0F, "%.2fx")) {
    props_changed = true;
  }
  ui_tooltip("Clip playback speed (0.25x slow-motion to 4.00x fast-motion).");
  if (ImGui::IsItemActivated()) {
    should_push_undo = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(76.0F);
  if (ImGui::SliderFloat("Opac", &opacity, 0.0F, 1.0F, "%.2f")) {
    props_changed = true;
  }
  ui_tooltip("Clip video opacity (0.00 transparent to 1.00 opaque).");
  if (ImGui::IsItemActivated()) {
    should_push_undo = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(76.0F);
  if (ImGui::SliderFloat("Vol", &volume, 0.0F, 2.0F, "%.2f")) {
    props_changed = true;
  }
  ui_tooltip("Clip audio gain multiplier (0.00 silent to 2.00 boost) used in Monitor Audio and Export.");
  if (ImGui::IsItemActivated()) {
    should_push_undo = true;
  }
  ImGui::SameLine();
  if (ImGui::Checkbox("Mute", &muted)) {
    props_changed = true;
    should_push_undo = true;
  }
  ui_tooltip("Mute audio for this clip in both live NLE preview and final export.");

  const char *fx_names[]{
      "Cut",       "Fade Black", "Fade White", "Cross Dissolve",
      "Dip Black", "Wipe Left",  "Wipe Right"};
  ImGui::SetNextItemWidth(130.0F);
  if (ImGui::Combo("Start FX", &in_fx, fx_names,
                   static_cast<int>(kTransitionOptions.size()))) {
    if (in_fx > 0 && in_fx_s <= 0.05F) {
      in_fx_s = std::clamp(settings_.workflow_config.default_transition_sec,
                           0.10F, 3.0F);
    }
    props_changed = true;
    should_push_undo = true;
  }
  ui_tooltip("Transition effect entering this clip.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::SliderFloat("##InDur", &in_fx_s, 0.0F, 3.0F, "%.2fs")) {
    props_changed = true;
  }
  ui_tooltip("Duration in seconds of Start FX transition.");
  if (ImGui::IsItemActivated()) {
    should_push_undo = true;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(130.0F);
  if (ImGui::Combo("End FX", &out_fx, fx_names,
                   static_cast<int>(kTransitionOptions.size()))) {
    if (out_fx > 0 && out_fx_s <= 0.05F) {
      out_fx_s = std::clamp(settings_.workflow_config.default_transition_sec,
                            0.10F, 3.0F);
    }
    props_changed = true;
    should_push_undo = true;
  }
  ui_tooltip("Transition effect exiting this clip.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0F);
  if (ImGui::SliderFloat("##OutDur", &out_fx_s, 0.0F, 3.0F, "%.2fs")) {
    props_changed = true;
  }
  ui_tooltip("Duration in seconds of End FX transition.");
  if (ImGui::IsItemActivated()) {
    should_push_undo = true;
  }

  if (should_push_undo && !trim_changed && !props_changed) {
    // Wait until a mutation actually occurs or capture pre-drag state once now.
    push_undo_state();
  }
  if (trim_changed) {
    const auto new_in = Timestamp{static_cast<std::int64_t>(
        std::llround(static_cast<double>(trim_range[0]) * 1'000'000.0))};
    const auto new_out = Timestamp{static_cast<std::int64_t>(
        std::llround(static_cast<double>(trim_range[1]) * 1'000'000.0))};
    if (new_in >= Timestamp::zero() && new_out > new_in &&
        new_out <= clip.take_duration) {
      try {
        if (should_push_undo) {
          push_undo_state();
          should_push_undo = false;
        }
        sequence_.trim(clip.id, new_in, new_out);
        sync_sequence_transport();
      } catch (const std::exception &error) {
        status_banner_ = std::string{"Cannot trim clip: "} + error.what();
      }
    }
  }
  if (props_changed) {
    try {
      if (should_push_undo) {
        push_undo_state();
      }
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
    } catch (const std::exception &error) {
      status_banner_ = std::string{"Cannot update clip: "} + error.what();
    }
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
                          try {
                            push_undo_state();
                            sequence_.update_clip_properties(
                                clip.id, clip.speed, clip.opacity, clip.volume,
                                clip.muted, {in_t, in_d}, {out_t, out_d});
                            sync_sequence_transport();
                          } catch (const std::exception &error) {
                            if (!undo_stack_.empty()) {
                              undo_stack_.pop_back();
                            }
                            status_banner_ =
                                std::string{"Cannot update transition: "} +
                                error.what();
                          }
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
                            if (clip.source_out.count() > kMinClipUs) {
                              try {
                                const Timestamp cand_in{
                                    std::clamp<Timestamp::rep>(
                                        drag_initial_in_.count() + dt_us, 0,
                                        clip.source_out.count() - kMinClipUs)};
                                sequence_.trim(clip.id, cand_in,
                                               clip.source_out);
                                sync_sequence_transport();
                              } catch (const std::exception &error) {
                                timeline_drag_mode_ = TimelineDragMode::none;
                                drag_clip_id_.clear();
                                status_banner_ =
                                    std::string{"Cannot trim left: "} +
                                    error.what();
                              }
                            }
                          } else if (timeline_drag_mode_ ==
                                     TimelineDragMode::trim_right) {
                            if (clip.take_duration.count() >=
                                clip.source_in.count() + kMinClipUs) {
                              try {
                                Timestamp cand_out{std::clamp<Timestamp::rep>(
                                    drag_initial_out_.count() + dt_us,
                                    clip.source_in.count() + kMinClipUs,
                                    clip.take_duration.count())};
                                if (timeline_snap_ &&
                                    std::abs(ImGui::GetMousePos().x -
                                             playhead_x) <= 8.0F) {
                                  const Timestamp snapped =
                                      clip.source_in +
                                      Timestamp{static_cast<Timestamp::rep>(
                                          std::llround(
                                              static_cast<double>(
                                                  (sequence_transport_
                                                       .playhead() -
                                                   start_us)
                                                      .count()) *
                                              clip.speed))};
                                  if (snapped >
                                          clip.source_in +
                                              Timestamp{kMinClipUs} &&
                                      snapped <= clip.take_duration) {
                                    cand_out = snapped;
                                  }
                                }
                                sequence_.trim(clip.id, clip.source_in,
                                               cand_out);
                                sync_sequence_transport();
                              } catch (const std::exception &error) {
                                timeline_drag_mode_ = TimelineDragMode::none;
                                drag_clip_id_.clear();
                                status_banner_ =
                                    std::string{"Cannot trim right: "} +
                                    error.what();
                              }
                            }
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
                            try {
                              push_undo_state();
                              sequence_.move(clip.id, drag_target_index_);
                              selected_clip_ =
                                  static_cast<int>(drag_target_index_);
                              sync_sequence_transport();
                            } catch (const std::exception &error) {
                              if (!undo_stack_.empty()) {
                                undo_stack_.pop_back();
                              }
                              status_banner_ =
                                  std::string{"Cannot reorder clip: "} +
                                  error.what();
                            }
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
      ImGui::TableSetupColumn("Bin", ImGuiTableColumnFlags_WidthStretch, 0.33F);
      ImGui::TableSetupColumn("Monitor", ImGuiTableColumnFlags_WidthStretch,
                              0.67F);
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
    settings_.export_config.output_filename = export_filename_buf_;
    settings_.export_config.title_text = title_overlay_buf_;
    settings_.export_config.title_subtitle = title_subtitle_buf_;
    const std::filesystem::path out_dir = resolved_export_dir();
    if (!is_safe_local_shell_path(out_dir)) {
      std::string msg = "Refused unsafe or remote export folder path.";
      status_banner_ = msg;
      if (out_message) {
        *out_message = std::move(msg);
      }
      return false;
    }
    std::error_code dir_ec;
    std::filesystem::create_directories(out_dir, dir_ec);
    if (dir_ec || is_reparse_point(out_dir)) {
      std::string msg = "Cannot prepare safe local export folder.";
      status_banner_ = msg;
      if (out_message) {
        *out_message = std::move(msg);
      }
      return false;
    }
    const bool mp4_format =
        (settings_.export_config.format == ExportFormat::mp4_h264_mf);
    const std::string base_name =
        sanitize_export_filename(export_filename_buf_, mp4_format);
    const std::filesystem::path raw_out_path =
        mp4_format ? (out_dir / utf8_to_path(base_name))
                   : (out_dir / utf8_to_path(base_name).stem());
    const std::filesystem::path out_path =
        resolve_unique_export_path(raw_out_path, overwrite_existing_export_);
    if (!is_contained_path(out_dir, out_path, false, false)) {
      std::string msg = "Refused export target outside Exports directory.";
      status_banner_ = msg;
      if (out_message) {
        *out_message = std::move(msg);
      }
      return false;
    }
    if (overwrite_existing_export_) {
      std::error_code exist_ec;
      if (std::filesystem::exists(out_path, exist_ec) && !exist_ec) {
        video_player_.invalidate_file(out_path);
        audio_playback_.invalidate_file(out_path);
        invalidate_bg_waveform(out_path);
      }
    }

    std::unordered_map<std::string, ExportCameraSource> cam_map;
    for (const auto &clip : sequence_.clips()) {
      const std::string key = clip.take_id + "|" + clip.camera_id;
      if (cam_map.find(key) == cam_map.end()) {
        cam_map.emplace(key,
                        resolve_camera_source(clip.take_id, clip.camera_id));
      }
    }

    if (settings_.workflow_config.auto_save_project_on_export) {
      try {
        const auto auto_proj_path = utf8_to_path(project_path_buf_);
        if (is_safe_local_shell_path(auto_proj_path)) {
          if (auto_proj_path.has_parent_path()) {
            std::error_code proj_dir_ec;
            std::filesystem::create_directories(auto_proj_path.parent_path(),
                                                proj_dir_ec);
          }
          save_sequence_project(sequence_, auto_proj_path);
          settings_.project_config.project_file = path_to_utf8(auto_proj_path);
          record_recent_project(settings_.project_config,
                                settings_.project_config.project_file);
          save_director_settings(settings_, ini_path_);
        }
      } catch (const std::exception &) {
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
    ImGui::BeginChild("ExportTabScroll", ImVec2(0.0F, 0.0F), false);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,
                          ImVec4(0.11F, 0.14F, 0.19F, 0.85F));
    if (ImGui::BeginChild("ExportProjectBanner", ImVec2(0.0F, 58.0F),
                          true)) {
      ImGui::TextColored(
          ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
          "Active Project: %s  |  Slate: %s  |  Dir: %s",
          settings_.project_config.project_name.empty()
              ? "Untitled Skyrim Film"
              : settings_.project_config.project_name.c_str(),
          settings_.project_config.scene_slate.empty()
              ? "Scene 01"
              : settings_.project_config.scene_slate.c_str(),
          settings_.project_config.director_name.empty()
              ? "Unassigned"
              : settings_.project_config.director_name.c_str());
      if (ImGui::Checkbox("Auto-Sync Export Name & Folder from Project",
                          &settings_.export_config.auto_sync_from_project)) {
        if (settings_.export_config.auto_sync_from_project) {
          sync_export_from_project(false, true);
        }
      }
      ui_tooltip("Automatically keep Output Filename synced to <Project>_<Slate>.mp4 when switching or editing projects.");
      ImGui::SameLine();
      if (ImGui::SmallButton("Sync All from Project (Name + Lower-Third)")) {
        sync_export_from_project(true, true);
        save_settings_safe("Synced Export filename, folder & Lower-Third from active Project.");
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("Project Settings ->")) {
        pending_tab_select_ = 3;
        pending_settings_subtab_ = 0;
      }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    int format_idx =
        settings_.export_config.format == ExportFormat::png_sequence ? 1 : 0;
    const char *formats[]{"MP4 (H.264 Video via Media Foundation)",
                          "PNG Image Sequence (Lossless)"};
    if (ImGui::Combo("Output Format", &format_idx, formats, 2)) {
      settings_.export_config.format = (format_idx == 1)
                                           ? ExportFormat::png_sequence
                                           : ExportFormat::mp4_h264_mf;
      if (settings_.export_config.auto_sync_from_project) {
        sync_export_from_project(false, true);
      }
    }
    ui_tooltip("Choose inbox Windows Media Foundation H.264 MP4 video or a lossless frame-by-frame PNG image sequence.");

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
    ui_tooltip("Target H.264 video bitrate tier. Higher bitrates preserve detail at the cost of larger export files.");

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
    ui_tooltip("Output deliverable dimensions. 720p renders fastest; 1920x1200 matches native 16:10 displays.");

    int fps_idx = (settings_.export_config.fps == 24)
                      ? 0
                      : ((settings_.export_config.fps == 60) ? 2 : 1);
    const char *fps_labels[]{"24 fps (Cinema)", "30 fps", "60 fps"};
    if (ImGui::Combo("Frame Rate", &fps_idx, fps_labels, 3)) {
      settings_.export_config.fps =
          (fps_idx == 0) ? 24 : ((fps_idx == 2) ? 60 : 30);
    }
    ui_tooltip("Output cadence (24 fps classic cinema look, 30 fps standard, 60 fps smooth gameplay).");

    ImGui::Checkbox("Include Game Audio (AAC 48 kHz)",
                    &settings_.export_config.include_game_audio);
    ui_tooltip("Mux mixed timeline game audio at 48 kHz AAC into the exported .mp4 deliverable.");
    ImGui::SameLine();
    ImGui::Checkbox("Overwrite existing file", &overwrite_existing_export_);
    ui_tooltip("When unchecked, exports safely auto-number (Name (1).mp4) instead of overwriting prior deliverables.");

    ImGui::Separator();
    ImGui::TextUnformatted(
        "Quick Finishing (Master Fades & Lower-Third Broadcast Studio)");
    ImGui::SetNextItemWidth(155.0F);
    ImGui::SliderFloat("Master Fade In",
                       &settings_.export_config.master_fade_in_sec, 0.0F, 3.0F,
                       "%.2fs");
    ui_tooltip("Synchronized video & audio fade-in from black at the start of the exported deliverable.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(155.0F);
    ImGui::SliderFloat("Master Fade Out",
                       &settings_.export_config.master_fade_out_sec, 0.0F, 3.0F,
                       "%.2fs");
    ui_tooltip("Synchronized video & audio fade-out to black at the end of the exported deliverable.");
    ImGui::SameLine();
    ImGui::Checkbox("Preview Title on Monitor", &show_title_preview_);
    ui_tooltip("Overlay a live proportional Lower-Third placement preview on the NLE Video Monitor.");

    ImGui::SetNextItemWidth(175.0F);
    float gain_pct = settings_.export_config.master_audio_gain * 100.0F;
    if (ImGui::SliderFloat("Master Audio Gain", &gain_pct, 0.0F, 200.0F,
                           "%.0f%%")) {
      settings_.export_config.master_audio_gain =
          std::clamp(gain_pct / 100.0F, 0.0F, 2.0F);
    }
    ui_tooltip("Master audio level multiplier applied evenly during AAC export (single-pass float mix before clamping).");
    ImGui::SameLine();
    ImGui::Checkbox("Peak Normalize (-1 dBFS)",
                    &settings_.export_config.audio_normalize_peak);
    ui_tooltip("Scan non-muted timeline clips and normalize peak program loudness to -1.0 dBFS before Master Gain & Fades.");

    ImGui::SetNextItemWidth(250.0F);
    if (ImGui::InputTextWithHint("Headline", "Primary scene / character slate...",
                                 title_overlay_buf_,
                                 sizeof(title_overlay_buf_))) {
      settings_.export_config.title_text = title_overlay_buf_;
    }
    ui_tooltip("Primary Lower-Third title line (supports A-Z, 0-9, + % & # ? [ ] | : - /).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(235.0F);
    if (ImGui::InputTextWithHint("Subtitle", "Optional role / lens metadata...",
                                 title_subtitle_buf_,
                                 sizeof(title_subtitle_buf_))) {
      settings_.export_config.title_subtitle = title_subtitle_buf_;
    }
    ui_tooltip("Optional smaller second metadata line below the headline.");

    // 3x3 Screen Placement Grid + Fine X/Y Offset + Safe Margin
    ImGui::BeginGroup();
    ImGui::TextUnformatted("Placement Grid:");
    struct GridSlot {
      int pos_id;
      const char *label;
    };
    static constexpr std::array<GridSlot, 9> kGrid = {{
        {4, "TL"}, {2, "TC"}, {5, "TR"},
        {6, "ML"}, {7, "C"},  {8, "MR"},
        {0, "BL"}, {1, "BC"}, {3, "BR"},
    }};
    for (std::size_t gi = 0; gi < kGrid.size(); ++gi) {
      if (gi % 3U != 0U) {
        ImGui::SameLine();
      }
      const bool active = (settings_.export_config.title_position == kGrid[gi].pos_id);
      if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22F, 0.54F, 0.82F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28F, 0.64F, 0.94F, 1.0F));
      }
      char btn_id[24]{};
      std::snprintf(btn_id, sizeof(btn_id), "%s##TitleGrid%d",
                    kGrid[gi].label, kGrid[gi].pos_id);
      if (ImGui::Button(btn_id, ImVec2(32.0F, 22.0F))) {
        settings_.export_config.title_position = kGrid[gi].pos_id;
      }
      if (active) {
        ImGui::PopStyleColor(2);
      }
    }
    ImGui::EndGroup();
    ui_tooltip("9-zone screen anchor (Top/Mid/Bottom x Left/Center/Right).");

    ImGui::SameLine(0.0F, 18.0F);
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(135.0F);
    ImGui::SliderFloat("X Off %", &settings_.export_config.title_offset_x_pct,
                       -45.0F, 45.0F, "%+.1f%%");
    ui_tooltip("Fine horizontal nudge in % of frame width.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(135.0F);
    ImGui::SliderFloat("Y Off %", &settings_.export_config.title_offset_y_pct,
                       -45.0F, 45.0F, "%+.1f%%");
    ui_tooltip("Fine vertical nudge in % of frame height.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Center Offsets")) {
      settings_.export_config.title_offset_x_pct = 0.0F;
      settings_.export_config.title_offset_y_pct = 0.0F;
    }

    ImGui::SetNextItemWidth(92.0F);
    ImGui::SliderFloat("Start", &settings_.export_config.title_start_sec, 0.0F,
                       120.0F, "%.1fs");
    ui_tooltip("Start delay in seconds from beginning of timeline.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(92.0F);
    ImGui::SliderFloat("Dur", &settings_.export_config.title_duration_sec, 0.5F,
                       15.0F, "%.1fs");
    ui_tooltip("Visible hold duration in seconds.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(85.0F);
    ImGui::SliderFloat("Fade", &settings_.export_config.title_fade_sec, 0.0F,
                       3.0F, "%.2fs");
    ui_tooltip("Fade-in & fade-out ramp in seconds (0 = instant cut).");
    ImGui::SameLine();
    ImGui::Checkbox("Title Safe (10%)", &settings_.export_config.title_safe_margin);

    ImGui::SetNextItemWidth(95.0F);
    ImGui::SliderFloat("Scale", &settings_.export_config.title_scale, 0.6F,
                       2.0F, "%.2fx");
    ui_tooltip("Scale multiplier for title text & backdrop.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0F);
    ImGui::SliderFloat("Box Alpha", &settings_.export_config.title_box_opacity,
                       0.0F, 1.0F, "%.2f");
    ui_tooltip("Backdrop opacity (0.00 = floating text with drop-shadow).");
    ImGui::SameLine();
    const char *theme_labels[]{"Nordic Gold", "Slate Blue", "Crimson Rec",
                               "Minimal"};
    ImGui::SetNextItemWidth(120.0F);
    ImGui::Combo("Theme", &settings_.export_config.title_accent_theme,
                 theme_labels, 4);
    ui_tooltip("Left accent stripe style.");
    ImGui::EndGroup();

    ImGui::Separator();
    if (ImGui::InputText("Output Filename", export_filename_buf_,
                         sizeof(export_filename_buf_))) {
      settings_.export_config.output_filename = export_filename_buf_;
    }
    ui_tooltip("Filename (inside Output Folder) for the final MP4 or PNG sequence folder.");
    const bool picker_busy = picker_open_.load(std::memory_order_acquire);
    const float field_w =
        std::max(220.0F, ImGui::GetContentRegionAvail().x * 0.56F);
    ImGui::SetNextItemWidth(field_w);
    ImGui::InputText("##OutputFolder", export_folder_buf_,
                     sizeof(export_folder_buf_));
    ui_tooltip("Destination folder where finished exports are written.");
    ImGui::SameLine();
    ImGui::BeginDisabled(picker_busy);
    if (ImGui::Button("Browse...##ExpDir")) {
      launch_path_picker(PickerTarget::export_folder, resolved_export_dir());
    }
    ImGui::EndDisabled();
    ui_tooltip("Choose a local Export Output Folder using Windows Folder Browser.");
    ImGui::SameLine();
    if (ImGui::Button("Default##ExpDir")) {
      const std::string def = path_to_utf8(default_export_dir_);
      std::memset(export_folder_buf_, 0, sizeof(export_folder_buf_));
      std::memcpy(export_folder_buf_, def.data(),
                  std::min<std::size_t>(def.size(),
                                        sizeof(export_folder_buf_) - 1));
      settings_.export_config.output_folder = def;
      save_settings_safe("Restored default Export folder.");
      scan_exports_directory();
    }
    ui_tooltip("Restore default Documents\\My Games\\Skyrim Special Edition\\SkyrimCinema\\Exports folder.");
    ImGui::SameLine();
    ImGui::TextUnformatted("Output Folder");

    ImGui::SetNextItemWidth(field_w);
    ImGui::InputText("##ProjectFile", project_path_buf_,
                     sizeof(project_path_buf_));
    ui_tooltip("Path to the non-destructive .scproj.json project / EDL file.");
    ImGui::SameLine();
    ImGui::BeginDisabled(picker_busy);
    if (ImGui::Button("Browse...##ProjFile")) {
      launch_path_picker(PickerTarget::project_file,
                         utf8_to_path(project_path_buf_));
    }
    ImGui::EndDisabled();
    ui_tooltip("Select .scproj.json location.");
    ImGui::SameLine();
    if (ImGui::Button("Default##ProjFile")) {
      const std::string def = path_to_utf8(
          resolved_export_dir() / "SkyrimCinemaProject.scproj.json");
      std::memset(project_path_buf_, 0, sizeof(project_path_buf_));
      std::memcpy(project_path_buf_, def.data(),
                  std::min<std::size_t>(def.size(),
                                        sizeof(project_path_buf_) - 1));
      status_banner_ = "Restored default project file path.";
    }
    ui_tooltip("Reset project file path into the current Output Folder.");
    ImGui::SameLine();
    ImGui::TextUnformatted("Project / EDL File");

    if (ImGui::Button("Save Export Settings")) {
      settings_.export_config.output_folder = export_folder_buf_;
      settings_.export_config.title_text = title_overlay_buf_;
      settings_.export_config.title_subtitle = title_subtitle_buf_;
      save_settings_safe("Saved export configuration to SkyrimCinema.ini.");
      scan_exports_directory();
    }
    ui_tooltip("Persist finishing settings and Output Folder to SkyrimCinema.ini.");
    ImGui::SameLine();
    if (ImGui::Button("Export Sequence Project / EDL (.scproj.json)")) {
      save_project_file();
    }
    ui_tooltip("Write Timeline clips, trims, and transitions to the .scproj.json project file.");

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

    const bool can_export = !sequence_.clips().empty() && !prog.running;
    ImGui::BeginDisabled(!can_export);
    if (can_export) {
      ImGui::PushStyleColor(ImGuiCol_Button,
                            ImVec4(0.14F, 0.52F, 0.28F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(0.18F, 0.66F, 0.36F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            ImVec4(0.11F, 0.42F, 0.22F, 1.0F));
    }
    if (ImGui::Button("Render Final MP4 / PNG Video")) {
      (void)start_sequence_export();
    }
    if (can_export) {
      ImGui::PopStyleColor(3);
    }
    ImGui::EndDisabled();
    ui_tooltip("Render the entire Timeline V1/A1 sequence in the background while you keep playing or previewing.");
    ImGui::SameLine();
    if (ImGui::Button("<- Back to Edit##BackEdit")) {
      pending_tab_select_ = 1;
    }
    ui_tooltip("Return directly to the Edit (NLE) timeline to adjust cuts, speed, or audio mix.");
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
          if (is_safe_local_shell_path(rec.path) &&
              is_contained_path(resolved_export_dir(), rec.path,
                                !rec.is_png_sequence, rec.is_png_sequence)) {
            const HINSTANCE rc =
                ShellExecuteW(nullptr, L"open", rec.path.c_str(), nullptr,
                              nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(rc) <= 32) {
              status_banner_ = "Failed to open export '" + rec.name + "'.";
            }
          } else {
            status_banner_ = "Refused opening unsafe export path.";
          }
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
    ImGui::EndChild();
  }

  // -------------------------------------------------------------------------
  // Tab 4: Settings — 5-Sub-Tab Pro Studio Hub
  // -------------------------------------------------------------------------

  void DirectorUI::render_settings_tab() {
    if (slot_conflict_reports_.size() != 4) {
      refresh_conflict_cache();
    }

    if (!ImGui::BeginTabBar("SettingsSubTabs")) {
      return;
    }
    const int req_subtab = pending_settings_subtab_;
    pending_settings_subtab_ = -1;

    if (ImGui::BeginTabItem("Project", nullptr,
                            (req_subtab == 0) ? ImGuiTabItemFlags_SetSelected : 0)) {
      ImGui::BeginChild("SettingsProjectScroll", ImVec2(0.0F, 0.0F), false);
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Active Production & Project Management");

      const float meta_w =
          std::max(220.0F, ImGui::GetContentRegionAvail().x * 0.42F);
      ImGui::SetNextItemWidth(meta_w);
      if (ImGui::InputText("Project Name", project_name_buf_,
                           sizeof(project_name_buf_))) {
        settings_.project_config.project_name = project_name_buf_;
        if (settings_.export_config.auto_sync_from_project) {
          sync_export_from_project(false, true);
        }
      }
      ui_tooltip("Production title shown in the Director header and synced to Export filename / Lower-Third slate.");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(meta_w * 0.78F);
      if (ImGui::InputText("Director", director_name_buf_,
                           sizeof(director_name_buf_))) {
        settings_.project_config.director_name = director_name_buf_;
      }

      ImGui::SetNextItemWidth(meta_w * 0.65F);
      if (ImGui::InputText("Scene Slate", scene_slate_buf_,
                           sizeof(scene_slate_buf_))) {
        settings_.project_config.scene_slate = scene_slate_buf_;
        if (settings_.export_config.auto_sync_from_project) {
          sync_export_from_project(false, true);
        }
      }
      ImGui::SameLine();
      ImGui::SetNextItemWidth(
          std::max(180.0F, ImGui::GetContentRegionAvail().x - 70.0F));
      if (ImGui::InputText("Notes", project_notes_buf_,
                           sizeof(project_notes_buf_))) {
        settings_.project_config.notes = project_notes_buf_;
      }

      ImGui::PushStyleColor(ImGuiCol_Button,
                            ImVec4(0.16F, 0.46F, 0.28F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(0.22F, 0.58F, 0.36F, 1.0F));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            ImVec4(0.12F, 0.36F, 0.22F, 1.0F));
      if (ImGui::Button("New Project (Create Folders)")) {
        create_new_project_scaffold();
      }
      ImGui::PopStyleColor(3);
      ui_tooltip("Creates a dedicated Projects/<Name>/{Takes,Exports,Screenshots,Projects} folder tree and switches active folders + timeline cleanly.");

      ImGui::SameLine();
      if (ImGui::Button("Save Project")) {
        save_project_file();
      }
      ui_tooltip("Save current Timeline V1 edit, cuts, transitions, and metadata to the active .scproj.json file.");

      ImGui::SameLine();
      if (ImGui::Button("Load Project")) {
        load_project_file();
      }
      ui_tooltip("Load the .scproj.json project file into Timeline V1 (auto-detects scaffolded Takes/Exports folders).");

      ImGui::SameLine();
      if (ImGui::Button("Apply Slate -> Lower-Third")) {
        apply_project_slate_to_lower_third();
      }
      ui_tooltip("Copy Project Name, Scene Slate, and Director into Export Lower-Third Title & Subtitle.");

      ImGui::SameLine();
      if (ImGui::Button("Save All Settings##Proj")) {
        settings_.export_config.output_folder = export_folder_buf_;
        settings_.storage_config.takes_folder = takes_folder_buf_;
        settings_.storage_config.screenshots_folder = screenshots_folder_buf_;
        settings_.project_config.project_name = project_name_buf_;
        settings_.project_config.director_name = director_name_buf_;
        settings_.project_config.scene_slate = scene_slate_buf_;
        settings_.project_config.notes = project_notes_buf_;
        settings_.project_config.project_file = project_path_buf_;
        save_settings_safe("Saved project metadata and Director settings to SkyrimCinema.ini.");
        scan_takes_directory();
        scan_exports_directory();
        refresh_storage_status();
      }

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Project Folders & Locations");
      const bool proj_picker_busy =
          picker_open_.load(std::memory_order_acquire);
      const float proj_field_w =
          std::max(220.0F, ImGui::GetContentRegionAvail().x * 0.50F);

      ImGui::SetNextItemWidth(proj_field_w);
      ImGui::InputText("##ProjTakesFolder", takes_folder_buf_,
                       sizeof(takes_folder_buf_));
      ImGui::SameLine();
      ImGui::BeginDisabled(proj_picker_busy);
      if (ImGui::Button("Browse...##ProjTakesDir")) {
        launch_path_picker(PickerTarget::takes_folder, resolved_takes_dir());
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Default##ProjTakesDir")) {
        const std::string def = path_to_utf8(default_takes_dir_);
        std::memset(takes_folder_buf_, 0, sizeof(takes_folder_buf_));
        std::memcpy(takes_folder_buf_, def.data(),
                    std::min<std::size_t>(def.size(),
                                          sizeof(takes_folder_buf_) - 1));
        settings_.storage_config.takes_folder = def;
        save_settings_safe("Restored default Takes folder.");
        scan_takes_directory();
        refresh_storage_status();
      }
      ImGui::SameLine();
      if (ImGui::Button("Open##ProjTakesDir")) {
        open_takes_folder();
      }
      ImGui::SameLine();
      ImGui::TextUnformatted("Takes Folder");

      ImGui::SetNextItemWidth(proj_field_w);
      ImGui::InputText("##ProjExportsFolder", export_folder_buf_,
                       sizeof(export_folder_buf_));
      ImGui::SameLine();
      ImGui::BeginDisabled(proj_picker_busy);
      if (ImGui::Button("Browse...##ProjExpDir")) {
        launch_path_picker(PickerTarget::export_folder, resolved_export_dir());
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Default##ProjExpDir")) {
        const std::string def = path_to_utf8(default_export_dir_);
        std::memset(export_folder_buf_, 0, sizeof(export_folder_buf_));
        std::memcpy(export_folder_buf_, def.data(),
                    std::min<std::size_t>(def.size(),
                                          sizeof(export_folder_buf_) - 1));
        settings_.export_config.output_folder = def;
        save_settings_safe("Restored default Exports folder.");
        scan_exports_directory();
      }
      ImGui::SameLine();
      if (ImGui::Button("Open##ProjExpDir")) {
        open_exports_folder();
      }
      ImGui::SameLine();
      ImGui::TextUnformatted("Exports Folder");

      ImGui::SetNextItemWidth(proj_field_w);
      ImGui::InputText("##ProjShotsFolder", screenshots_folder_buf_,
                       sizeof(screenshots_folder_buf_));
      ImGui::SameLine();
      ImGui::BeginDisabled(proj_picker_busy);
      if (ImGui::Button("Browse...##ProjShotsDir")) {
        launch_path_picker(PickerTarget::screenshots_folder,
                           resolved_screenshots_dir());
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Default##ProjShotsDir")) {
        const std::string def = path_to_utf8(default_screenshots_dir_);
        std::memset(screenshots_folder_buf_, 0, sizeof(screenshots_folder_buf_));
        std::memcpy(screenshots_folder_buf_, def.data(),
                    std::min<std::size_t>(def.size(),
                                          sizeof(screenshots_folder_buf_) - 1));
        settings_.storage_config.screenshots_folder = def;
        save_settings_safe("Restored default Screenshots folder.");
        scan_takes_directory();
      }
      ImGui::SameLine();
      if (ImGui::Button("Open##ProjShotsDir")) {
        open_screenshots_folder();
      }
      ImGui::SameLine();
      ImGui::TextUnformatted("Screenshots Folder");

      ImGui::SetNextItemWidth(proj_field_w);
      if (ImGui::InputText("##ProjFileBuf", project_path_buf_,
                           sizeof(project_path_buf_))) {
        settings_.project_config.project_file = project_path_buf_;
      }
      ImGui::SameLine();
      ImGui::BeginDisabled(proj_picker_busy);
      if (ImGui::Button("Browse...##ProjFileBrowse")) {
        const auto cur_proj_p = utf8_to_path(project_path_buf_);
        const auto seed_p = cur_proj_p.has_parent_path()
                                ? cur_proj_p.parent_path()
                                : resolved_export_dir();
        launch_path_picker(PickerTarget::project_file, seed_p);
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Default##ProjFileDef")) {
        const std::string def = path_to_utf8(
            resolved_export_dir() / "SkyrimCinemaProject.scproj.json");
        std::memset(project_path_buf_, 0, sizeof(project_path_buf_));
        std::memcpy(project_path_buf_, def.data(),
                    std::min<std::size_t>(def.size(),
                                          sizeof(project_path_buf_) - 1));
        settings_.project_config.project_file = def;
        save_settings_safe("Reset project file path to Exports\\SkyrimCinemaProject.scproj.json.");
      }
      ImGui::SameLine();
      ImGui::TextUnformatted("Project File (.scproj.json)");

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Storage Budget Policy");
      render_storage_gauge();
      float max_gb =
          static_cast<float>(settings_.storage_config.max_storage_gb);
      if (ImGui::SliderFloat("Max Take Storage (GB)", &max_gb, 0.25F, 250.0F,
                             "%.2f GB")) {
        settings_.storage_config.max_storage_gb = static_cast<double>(max_gb);
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        refresh_storage_status();
      }
      float min_free_gb =
          static_cast<float>(settings_.storage_config.min_free_disk_gb);
      if (ImGui::SliderFloat("Min Free Disk Reserve (GB)", &min_free_gb, 0.10F,
                             50.0F, "%.2f GB")) {
        settings_.storage_config.min_free_disk_gb =
            static_cast<double>(min_free_gb);
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        refresh_storage_status();
      }

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Recent Projects (%zu / 6)",
                         settings_.project_config.recent_projects.size());
      if (settings_.project_config.recent_projects.empty()) {
        ImGui::TextDisabled(
            "No recent projects recorded yet. Click 'New Project' or 'Save Project' to track recent productions here.");
      } else {
        int load_recent_idx = -1;
        int remove_recent_idx = -1;
        if (ImGui::BeginTable("RecentProjectsTable", 4,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
          ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 26.0F);
          ImGui::TableSetupColumn("Project File",
                                  ImGuiTableColumnFlags_WidthFixed, 220.0F);
          ImGui::TableSetupColumn("Full Path",
                                  ImGuiTableColumnFlags_WidthStretch);
          ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed,
                                  92.0F);
          ImGui::TableHeadersRow();
          for (int ri = 0;
               ri < static_cast<int>(
                        settings_.project_config.recent_projects.size());
               ++ri) {
            const std::string &rp =
                settings_.project_config.recent_projects[static_cast<std::size_t>(
                    ri)];
            const std::filesystem::path rpath = utf8_to_path(rp);
            const std::string fname = path_to_utf8(rpath.filename());
            ImGui::PushID(ri + 7200);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%d", ri + 1);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(fname.empty() ? rp.c_str() : fname.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", rp.c_str());
            ImGui::TableSetColumnIndex(3);
            if (ImGui::SmallButton("Load")) {
              load_recent_idx = ri;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("X")) {
              remove_recent_idx = ri;
            }
            ImGui::PopID();
          }
          ImGui::EndTable();
        }
        if (load_recent_idx >= 0 &&
            load_recent_idx <
                static_cast<int>(
                    settings_.project_config.recent_projects.size())) {
          const std::string target_rp =
              settings_.project_config
                  .recent_projects[static_cast<std::size_t>(load_recent_idx)];
          load_project_from_path(utf8_to_path(target_rp));
        } else if (remove_recent_idx >= 0 &&
                   remove_recent_idx <
                       static_cast<int>(
                           settings_.project_config.recent_projects.size())) {
          settings_.project_config.recent_projects.erase(
              settings_.project_config.recent_projects.begin() +
              remove_recent_idx);
          save_settings_safe("Removed entry from Recent Projects list.");
        }
      }
      ImGui::EndChild();
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Workspace & Theme", nullptr,
                            (req_subtab == 1) ? ImGuiTabItemFlags_SetSelected : 0)) {
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Studio Theme & Visual Surface");
      static constexpr const char *kUiThemeNames[] = {
          "0. Cinema Dark Studio (Default)",
          "1. Original DEV Blue (Classic)",
          "2. I. Moth Priest's Codex (Dark Vellum)",
          "3. II. Mzulft Oculory (Dwemer Brass)",
          "4. III. Solitude Projection (35mm Charcoal)",
          "5. IV. Sovngarde Sky-Map (Aurora Indigo)",
      };
      int ui_theme_sel = std::clamp(settings_.ui_theme, 0, 5);
      ImGui::SetNextItemWidth(320.0F);
      if (ImGui::Combo("Studio Theme##UiTheme", &ui_theme_sel, kUiThemeNames,
                       6)) {
        settings_.ui_theme = ui_theme_sel;
        apply_ui_theme(settings_.ui_theme);
        save_settings_safe("Applied and saved UI theme.");
      }
      ui_tooltip("Switch live between Cinema Dark Studio (default), Original DEV Blue, and palettes inspired by all 4 Skyrim Cinema website themes.");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(160.0F);
      ImGui::SliderFloat("Panel Opacity", &settings_.panel_opacity, 0.40F,
                         1.00F, "%.2f");
      ui_tooltip("Adjust Director NLE window translucency over gameplay.");
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        save_settings_safe("Saved Panel Opacity.");
      }

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "NLE Workspace Management (Premiere / Avid Style)");
      if (ImGui::Button("Save Workspace##WsSave")) {
        capture_current_workspace_to_settings();
        save_settings_safe("Saved full NLE workspace layout (windows, sizes, pop-outs & compact bar) to SkyrimCinema.ini.");
      }
      ui_tooltip("Save all window positions, sizes, Pop-Out monitor locations, Viewfinder rect, Record compact width, and Live Monitor state.");
      ImGui::SameLine();
      ImGui::BeginDisabled(!settings_.workspace.has_saved_layout);
      if (ImGui::Button("Restore Workspace##WsRestore")) {
        apply_workspace_from_settings(true);
        status_banner_ = "Restored saved NLE workspace layout.";
      }
      ImGui::EndDisabled();
      ui_tooltip("Snap all panels and pop-out windows back to your saved workspace coordinates.");
      ImGui::SameLine();
      if (ImGui::Button("Reset Default Workspace##WsReset")) {
        settings_.workspace = WorkspaceLayoutConfig{};
        record_show_takes_pane_ = true;
        show_record_live_monitor_ = true;
        record_monitor_height_ = 215.0F;
        popout_monitor_ = false;
        popout_record_monitor_ = false;
        op_state_.show_preview_monitor = true;
        record_expanded_width_ = 1260.0F;
        pending_main_win_w_ = 1260.0F;
        pending_main_win_h_ = 850.0F;
        save_settings_safe("Reset workspace layout to studio defaults.");
      }
      ui_tooltip("Clear custom saved window geometry and restore default 1260x850 studio layout.");

      if (settings_.workspace.has_saved_layout) {
        const auto &ws = settings_.workspace;
        ImGui::TextDisabled(
            "Saved Workspace: Main %.0fx%.0f @ (%.0f, %.0f) | Compact %.0fpx | "
            "Takes=%s | PopOutNLE=%s | PopOutRec=%s | Viewfinder=%s",
            static_cast<double>(ws.main_w), static_cast<double>(ws.main_h),
            static_cast<double>(ws.main_x), static_cast<double>(ws.main_y),
            static_cast<double>(ws.record_compact_w),
            ws.record_show_takes_pane ? "Shown" : "Compact",
            ws.popout_nle_monitor ? "Open" : "Docked",
            ws.popout_record_monitor ? "Open" : "Docked",
            ws.show_viewfinder ? "Shown" : "Hidden");
      } else {
        ImGui::TextDisabled(
            "Workspace: Using automatic screen-fit sizing (click Save Workspace to lock your custom layout).");
      }

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Quick Layout Presets");
      if (ImGui::Button("Dual-Pane Studio (1260x850)")) {
        apply_workspace_preset(0);
      }
      ui_tooltip("Full dual-pane Record/Edit window with docked monitors and Takes table shown.");
      ImGui::SameLine();
      if (ImGui::Button("Compact Record Bar (690x850)")) {
        apply_workspace_preset(1);
      }
      ui_tooltip("Snaps directly to the Record tab in compact 690px mode (Takes pane hidden) so the Skyrim viewport stays clear.");
      ImGui::SameLine();
      if (ImGui::Button("Pop-Out Dual Monitors")) {
        apply_workspace_preset(2);
      }
      ui_tooltip("Detaches both the Record Live Monitor and NLE Program/Source Video Monitor into independent floating windows.");

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Named Workspace Slots (3 Custom Presets)");
      if (ImGui::BeginTable("NamedWorkspaceSlotsTable", 4,
                            ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Slot", ImGuiTableColumnFlags_WidthFixed,
                                52.0F);
        ImGui::TableSetupColumn("Workspace Name",
                                ImGuiTableColumnFlags_WidthFixed, 220.0F);
        ImGui::TableSetupColumn("Layout Summary",
                                ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed,
                                155.0F);
        ImGui::TableHeadersRow();
        for (int s_idx = 0;
             s_idx < static_cast<int>(settings_.workspace_slots.size());
             ++s_idx) {
          const auto &slot =
              settings_.workspace_slots[static_cast<std::size_t>(s_idx)];
          ImGui::PushID(s_idx + 7600);
          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          ImGui::Text("Slot %d", s_idx + 1);
          ImGui::TableSetColumnIndex(1);
          ImGui::SetNextItemWidth(-FLT_MIN);
          if (ImGui::InputText(
                  "##SlotName",
                  workspace_slot_name_bufs_[static_cast<std::size_t>(s_idx)],
                  sizeof(workspace_slot_name_bufs_[static_cast<std::size_t>(
                      s_idx)]))) {
            settings_.workspace_slots[static_cast<std::size_t>(s_idx)].name =
                workspace_slot_name_bufs_[static_cast<std::size_t>(s_idx)];
          }
          ImGui::TableSetColumnIndex(2);
          if (slot.layout.has_saved_layout) {
            ImGui::Text("%.0fx%.0f | Compact %.0fpx | PopNLE=%s",
                        static_cast<double>(slot.layout.main_w),
                        static_cast<double>(slot.layout.main_h),
                        static_cast<double>(slot.layout.record_compact_w),
                        slot.layout.popout_nle_monitor ? "On" : "Off");
          } else {
            ImGui::TextDisabled("Empty slot (click Save Here)");
          }
          ImGui::TableSetColumnIndex(3);
          if (ImGui::SmallButton("Save Here")) {
            save_workspace_to_slot(s_idx);
          }
          ImGui::SameLine();
          ImGui::BeginDisabled(!slot.layout.has_saved_layout);
          if (ImGui::SmallButton("Load")) {
            load_workspace_from_slot(s_idx);
          }
          ImGui::EndDisabled();
          ImGui::PopID();
        }
        ImGui::EndTable();
      }

      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Workflow", nullptr,
                            (req_subtab == 2) ? ImGuiTabItemFlags_SetSelected : 0)) {
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Acquisition & Editorial Automation");

      bool wf_changed = false;
      if (ImGui::Checkbox("Auto-Queue Recorded Take to Timeline V1",
                          &settings_.workflow_config.auto_queue_recorded_take)) {
        wf_changed = true;
      }
      ui_tooltip("Automatically append each completed live take onto Timeline V1 immediately after Stop.");

      if (ImGui::Checkbox("Auto-Open Edit (NLE) Tab After Recording Stops",
                          &settings_.workflow_config.auto_open_edit_after_rec)) {
        wf_changed = true;
      }
      ui_tooltip("Jump cleanly from Record -> Edit (NLE) when a take finishes.");

      if (ImGui::Checkbox("Default Hide Game HUD on Rec",
                          &settings_.workflow_config.default_hide_hud_on_rec)) {
        op_state_.hide_game_hud_on_rec =
            settings_.workflow_config.default_hide_hud_on_rec;
        wf_changed = true;
      }
      ui_tooltip("Set the default state of 'Hide Game HUD on Rec' for live acquisition.");

      if (ImGui::Checkbox("Auto-Save Project (.scproj.json) Before Export",
                          &settings_.workflow_config.auto_save_project_on_export)) {
        wf_changed = true;
      }
      ui_tooltip("Automatically save your timeline edit to the active .scproj.json file whenever you launch a render.");

      if (ImGui::Checkbox("Default Timeline Snap to Cut Boundaries",
                          &settings_.workflow_config.default_timeline_snap)) {
        timeline_snap_ = settings_.workflow_config.default_timeline_snap;
        wf_changed = true;
      }
      ui_tooltip("Enable magnetic playhead snapping by default in the NLE Timeline.");

      if (ImGui::Checkbox("Default Live WASAPI Audio Monitoring",
                          &settings_.workflow_config.default_monitor_audio)) {
        monitor_muted_ = !settings_.workflow_config.default_monitor_audio;
        wf_changed = true;
      }
      ui_tooltip("Unmute live 48 kHz WASAPI monitor audio on startup (toggleable per-session in NLE Monitor).");

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Game Audio Mix (Live Skyrim Categories — Keeps World SFX)");
      if (ImGui::Checkbox("Mute Game Music (Keep World SFX & Ambience)",
                          &settings_.workflow_config.mute_game_music)) {
        wf_changed = true;
      }
      ui_tooltip("Programmatically silences Skyrim's Music BGSSoundCategory on the game thread while keeping all world sound effects, footsteps, and ambience intact.");
      if (ImGui::Checkbox("Mute Game Voice Dialogue (Keep World SFX & Ambience)",
                          &settings_.workflow_config.mute_game_voice)) {
        wf_changed = true;
      }
      ui_tooltip("Programmatically silences Skyrim's Voice dialogue BGSSoundCategory while keeping all world sound effects, footsteps, and ambience intact.");

      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.85F, 0.72F, 0.42F, 1.0F),
                         "Editorial Defaults");
      ImGui::SetNextItemWidth(220.0F);
      if (ImGui::SliderFloat("Default Still Clip Duration",
                             &settings_.workflow_config.default_still_duration_sec,
                             1.0F, 15.0F, "%.1f s")) {
        wf_changed = true;
      }
      ui_tooltip("Duration used when inserting [IMG] still screenshots onto Timeline V1.");

      ImGui::SetNextItemWidth(220.0F);
      if (ImGui::SliderFloat("Default Transition Duration",
                             &settings_.workflow_config.default_transition_sec,
                             0.10F, 3.00F, "%.2f s")) {
        wf_changed = true;
      }
      ui_tooltip("Default length applied when enabling a non-Cut Start FX or End FX transition in the Clip Inspector.");

      if (wf_changed) {
        status_banner_ = "Workflow setting updated (click Save Workflow Settings to persist across sessions).";
      }
      if (ImGui::Button("Save Workflow Settings")) {
        save_settings_safe("Saved Workflow settings to SkyrimCinema.ini.");
      }

      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Hotkeys", nullptr,
                            (req_subtab == 3) ? ImGuiTabItemFlags_SetSelected : 0)) {
      ImGui::TextUnformatted(
          "Scope A - Global Hotkeys & Live Skyrim ControlMap Conflict Studio");
      if (ImGui::Button("Apply Function-Key Safe Preset (Recommended)")) {
        apply_hotkey_preset(settings_, HotkeyPreset::function_keys);
        conflict_prompt_.active = false;
        save_settings_safe(
            "Applied Function-Key Safe Preset (Shift+F8/F6/F7/F10).");
      }
      ui_tooltip("Bind non-conflicting Function-Key global hotkeys (Shift+F8 Panel, Shift+F6 Rec, Shift+F7 Pause, Shift+F10 Stop).");
      ImGui::SameLine();
      if (ImGui::Button("Apply Numpad Filmmaker Preset")) {
        apply_hotkey_preset(settings_, HotkeyPreset::numpad);
        conflict_prompt_.active = false;
        save_settings_safe("Applied Numpad Preset (Shift+F8, NumPad7/8/9).");
      }
      ui_tooltip("Bind dedicated Numpad transport hotkeys (Shift+F8 Panel, NumPad7/8/9 Record/Pause/Stop).");
      ImGui::SameLine();
      if (ImGui::Button("Rescan Skyrim ControlMap")) {
        if (rescan_controlmap_fn_) {
          auto fresh = rescan_controlmap_fn_();
          if (!fresh.empty()) {
            set_game_key_bindings(std::move(fresh));
            status_banner_ = "Rescanned live Skyrim ControlMap (" +
                             std::to_string(game_key_bindings_.size()) +
                             " key bindings).";
          } else {
            status_banner_ =
                "Requested live Skyrim ControlMap rescan on game thread...";
          }
        } else {
          refresh_conflict_cache();
        }
      }
      ui_tooltip("Re-scan live Skyrim RE::ControlMap keyboard bindings (including custom mods) to update conflict status.");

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
              "Scope B - In-Panel NLE Shortcuts (Zero Gameplay Conflict)",
              ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto shortcuts = panel_nle_shortcuts();
        if (ImGui::BeginTable("NleShortcutsTable", 3,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
          ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthFixed,
                                  120.0F);
          ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed,
                                  90.0F);
          ImGui::TableSetupColumn("Function",
                                  ImGuiTableColumnFlags_WidthStretch);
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

      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("System & Diagnostics", nullptr,
                            (req_subtab == 4) ? ImGuiTabItemFlags_SetSelected : 0)) {
      if (ImGui::Checkbox("Trace Logging (SkyrimCinema.log)",
                          &settings_.trace_logging)) {
        if (auto logger = spdlog::default_logger()) {
          const auto level = settings_.trace_logging ? spdlog::level::trace
                                                     : spdlog::level::info;
          logger->set_level(level);
          logger->flush_on(spdlog::level::warn);
        }
      }
      ui_tooltip("Enable detailed diagnostic trace output in SKSE\\SkyrimCinema.log.");
      ImGui::SameLine();
      if (ImGui::Button("Save System Settings")) {
        save_settings_safe("Saved System settings to SkyrimCinema.ini.");
      }

      ImGui::Separator();
      {
        const bool anomaly =
            live_telemetry_.controlmap_valid &&
            !live_telemetry_.block_kbm_desired &&
            !live_telemetry_.menus_or_paused &&
            !live_telemetry_.engine_freecam_active &&
            (live_telemetry_.controlmap_ignore_kbm ||
             live_telemetry_.controlmap_missing_bits != 0U);
        const bool suspended =
            live_telemetry_.block_kbm_desired ||
            live_telemetry_.controls_suspended_by_cinema;
        const ImVec4 diag_col =
            anomaly ? ImVec4(0.98F, 0.32F, 0.32F, 1.0F)
                    : (suspended ? ImVec4(0.45F, 0.86F, 1.0F, 1.0F)
                                 : (live_telemetry_.controlmap_valid
                                        ? ImVec4(0.45F, 0.92F, 0.62F, 1.0F)
                                        : ImVec4(0.68F, 0.72F, 0.78F, 1.0F)));
        const char *diag_badge =
            anomaly ? "[ANOMALY - CLICK RESET]"
                    : (suspended ? "[SUSPENDED BY OVERLAY]"
                                 : (live_telemetry_.controlmap_valid
                                        ? "[HEALTHY]"
                                        : "[WAITING FOR GAME TICK]"));
        ImGui::TextColored(
            diag_col, "Input & ControlMap Diagnostics & Emergency Reset: %s",
            diag_badge);
        ImGui::Text(
            "Overlay: Panel=%s | OpMode=%s | LiveCam=%s | BlockDesired=%s | "
            "SuspendedByCinema=%s",
            panel_open_ref_ ? "OPEN" : "CLOSED",
            op_state_.active ? "ON" : "OFF",
            live_camera_preview_ ? "ON" : "OFF",
            live_telemetry_.block_kbm_desired ? "YES" : "NO",
            live_telemetry_.controls_suspended_by_cinema ? "YES" : "NO");
        ImGui::Text(
            "ControlMap: Valid=%s | ignoreKBM=%s | enabled=0x%08X | "
            "missing=0x%08X | textEntry=%d | Console=%s",
            live_telemetry_.controlmap_valid ? "YES" : "NO",
            live_telemetry_.controlmap_ignore_kbm ? "TRUE" : "false",
            static_cast<unsigned int>(live_telemetry_.controlmap_enabled_bits),
            static_cast<unsigned int>(live_telemetry_.controlmap_missing_bits),
            static_cast<int>(live_telemetry_.text_entry_count),
            live_telemetry_.console_open ? "OPEN" : "closed");
        ImGui::Text(
            "Camera & Recovery: EngineFreeCam=%s | OurFreeCam=%s | "
            "WatchdogHeals=%u | ManualResets=%u",
            live_telemetry_.engine_freecam_active ? "ACTIVE" : "off",
            live_telemetry_.free_cam_active ? "ON" : "off",
            static_cast<unsigned int>(live_telemetry_.watchdog_heal_count),
            static_cast<unsigned int>(live_telemetry_.manual_reset_count));
        ImGui::TextDisabled(
            "Global Panic Reset Hotkey: Ctrl+Shift+F12 (works even if controls "
            "are stuck) | Console: sccreset / scckeys diag");

        if (ImGui::Button("Run Live Control Check")) {
          if (request_input_diag_fn_) {
            request_input_diag_fn_();
          }
          char diag_buf[192]{};
          std::snprintf(
              diag_buf, sizeof(diag_buf),
              "Control Check: valid=%s ignoreKBM=%s enabled=0x%08X "
              "missing=0x%08X freeCam=%s (heals=%u resets=%u).",
              live_telemetry_.controlmap_valid ? "yes" : "no",
              live_telemetry_.controlmap_ignore_kbm ? "TRUE" : "false",
              static_cast<unsigned int>(live_telemetry_.controlmap_enabled_bits),
              static_cast<unsigned int>(live_telemetry_.controlmap_missing_bits),
              live_telemetry_.engine_freecam_active ? "ON" : "off",
              static_cast<unsigned int>(live_telemetry_.watchdog_heal_count),
              static_cast<unsigned int>(live_telemetry_.manual_reset_count));
          status_banner_ = diag_buf;
        }
        ui_tooltip("Trigger an immediate SKSE game-thread poll of Skyrim's ControlMap and PlayerCamera state.");
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.68F, 0.20F, 0.16F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(0.84F, 0.28F, 0.22F, 1.0F));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                              ImVec4(0.55F, 0.15F, 0.12F, 1.0F));
        if (ImGui::Button("Force Reset Controls & Camera (Ctrl+Shift+F12)")) {
          if (force_reset_controls_fn_) {
            force_reset_controls_fn_("SettingsResetBtn", true);
          } else {
            exit_live_cam_completely();
            notify_controls_reset_toast("SettingsResetBtn");
          }
        }
        ImGui::PopStyleColor(3);
        ui_tooltip("Unconditionally closes overlay/Blocking Mode, exits FreeCam, clears ignoreKeyboardMouse, and re-enables all Skyrim movement/look/menu controls.");
      }

      ImGui::Separator();
      const ImVec4 gov_col =
          (governor_policy_.pressure == ResourcePressure::critical)
              ? ImVec4(0.98F, 0.38F, 0.34F, 1.0F)
              : ((governor_policy_.pressure == ResourcePressure::elevated)
                     ? ImVec4(0.98F, 0.78F, 0.25F, 1.0F)
                     : ImVec4(0.45F, 0.92F, 0.62F, 1.0F));
      ImGui::TextColored(gov_col, "Precision Resource Governor: [%s]",
                         ResourceGovernor::pressure_label(governor_policy_.pressure));
      const double v_used =
          static_cast<double>(last_resource_sample_.vram_usage_bytes) /
          (1024.0 * 1024.0);
      const double v_budg =
          static_cast<double>(last_resource_sample_.vram_budget_bytes) /
          (1024.0 * 1024.0);
      const double ws_mib =
          static_cast<double>(last_resource_sample_.working_set_bytes) /
          (1024.0 * 1024.0);
      ImGui::Text(
          "VRAM: %.0f / %.0f MiB (%.1f%%) | Staging: %d slots | Preview: %dx%d | Export Yield: %dms",
          v_used, v_budg, governor_policy_.vram_ratio * 100.0,
          governor_policy_.target_staging_slots,
          governor_policy_.preview_max_width,
          governor_policy_.preview_max_height,
          governor_policy_.exporter_yield_ms);
      ImGui::Text(
          "Present p50/p95/p99: %.2f / %.2f / %.2f ms | Task: %llu us | Working Set: %.0f MiB | MFT: %s",
          governor_policy_.present_p50_ms, governor_policy_.present_p95_ms,
          governor_policy_.present_p99_ms,
          static_cast<unsigned long long>(last_resource_sample_.task_duration_us),
          ws_mib, last_resource_sample_.hardware_h264_active ? "HW ASIC" : "CPU");

      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }

  // -------------------------------------------------------------------------
  // ISccCommandTarget implementation (28 non-destructive `scc*` commands)
  // -------------------------------------------------------------------------

  SccResult DirectorUI::scc_status() {
    refresh_storage_status();
    refresh_conflict_cache();
    const CameraProfile *current_prof = active_profile();
    const CameraRig *current_rig = active_rig();
    const std::string prof = current_prof ? current_prof->name : "none";
    const std::string rig = current_rig ? current_rig->id : "none";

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
    {
      char cm_buf[220]{};
      std::snprintf(
          cm_buf, sizeof(cm_buf),
          "[scc] Input: ignoreKBM=%s, enabled=0x%08X, missing=0x%08X, "
          "freeCam=%s, blocking=%s, heals=%u, resets=%u",
          live_telemetry_.controlmap_ignore_kbm ? "TRUE" : "false",
          static_cast<unsigned int>(live_telemetry_.controlmap_enabled_bits),
          static_cast<unsigned int>(live_telemetry_.controlmap_missing_bits),
          live_telemetry_.engine_freecam_active ? "ON" : "off",
          is_live_camera_active_any() ? "ON" : "off",
          static_cast<unsigned int>(live_telemetry_.watchdog_heal_count),
          static_cast<unsigned int>(live_telemetry_.manual_reset_count));
      lines.emplace_back(cm_buf);
    }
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

    HotkeyBinding parsed{};
    try {
      parsed = parse_hotkey(combo);
    } catch (const std::exception &error) {
      return make_scc_result(false, {std::string{"[scc] "} + error.what()});
    }
    const std::string lower_combo = to_lower_copy(combo);
    const bool explicit_disable =
        (lower_combo == "disabled" || lower_combo == "none" ||
         lower_combo == "unbound" || lower_combo == "off");
    if (parsed.enabled && !is_supported_hotkey_vk(parsed.vk_code)) {
      return make_scc_result(false,
                             {"[scc] Unsupported hotkey combo '" +
                              std::string{combo} + "'."});
    }
    if (!parsed.enabled && !explicit_disable) {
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
    const CameraProfile *current = active_profile();
    if (current == nullptr) {
      return make_scc_result(false, {"[scc] No camera profiles loaded."});
    }
    const auto report = run_preflight(preflight_profile_snapshot(*current),
                                      preflight_conditions_);
    std::vector<std::string> lines;
    lines.push_back(std::string{"[scc] Preflight ("} + current->name +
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
    const std::string clean_label = strip_control_chars(label);
    const bool ok = start_recording(clean_label, &msg);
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
      if (!std::isfinite(value_gb)) {
        return make_scc_result(false, {"[scc] Storage cap must be finite."});
      }
      settings_.storage_config.max_storage_gb =
          std::clamp(value_gb, 0.25, 2000.0);
      save_settings_safe("Updated storage cap via console command.");
    } else if (subcmd == "reserve") {
      if (!std::isfinite(value_gb)) {
        return make_scc_result(false, {"[scc] Disk reserve must be finite."});
      }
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
      const double dur_sec =
          std::isfinite(t.duration_seconds)
              ? std::clamp(t.duration_seconds, 0.0, 86400.0)
              : 0.0;
      const auto dur = format_timecode(
          Timestamp{static_cast<std::int64_t>(std::llround(dur_sec * 1'000'000.0))});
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
    const CameraProfile *prof = active_profile();
    if (prof == nullptr) {
      return make_scc_result(false, {"[scc] No profiles loaded."});
    }
    const auto &rigs = prof->rigs;
    if (rigs.empty()) {
      return make_scc_result(false, {"[scc] Active profile has no rigs."});
    }
    std::size_t idx_1 = 0;
    const char *begin = id_or_index.data();
    const char *end = begin + id_or_index.size();
    const auto [ptr, ec] = std::from_chars(begin, end, idx_1);
    if (!id_or_index.empty() && ec == std::errc{} && ptr == end &&
        idx_1 >= 1 && idx_1 <= rigs.size()) {
      selected_rig_ = static_cast<int>(idx_1 - 1);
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
    if (!std::isfinite(fov_deg)) {
      return make_scc_result(false, {"[scc] FOV must be finite."});
    }
    if (profiles_.empty()) {
      return make_scc_result(false, {"[scc] No profiles loaded."});
    }
    const int p_idx =
        std::clamp(selected_profile_, 0, static_cast<int>(profiles_.size()) - 1);
    selected_profile_ = p_idx;
    auto &rigs = profiles_[static_cast<std::size_t>(p_idx)].rigs;
    if (rigs.empty()) {
      return make_scc_result(false, {"[scc] Active profile has no rigs."});
    }
    const int r_idx =
        std::clamp(selected_rig_, 0, static_cast<int>(rigs.size()) - 1);
    selected_rig_ = r_idx;
    const float clamped = static_cast<float>(std::clamp(fov_deg, 20.0, 120.0));
    auto &rig = rigs[static_cast<std::size_t>(r_idx)];
    rig.fov_degrees = clamped;
    return make_scc_result(
        true,
        {"[scc] Set rig '" + rig.id + "' FOV to " +
         std::to_string(static_cast<int>(std::lround(clamped))) + " deg."});
  }

  SccResult DirectorUI::scc_nle_play(double rate) {
    if (!std::isfinite(rate)) {
      return make_scc_result(false, {"[scc] Playback rate must be finite."});
    }
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    if (std::abs(rate) < 1.0e-6) {
      active.press_k();
      return make_scc_result(true, {"[scc] NLE paused."});
    }
    active.press_k();
    const double mag = std::abs(rate);
    const int taps = (mag <= 1.5) ? 1 : ((mag <= 3.0) ? 2 : ((mag <= 6.0) ? 3 : 4));
    if (rate < 0.0) {
      for (int t = 0; t < taps; ++t) {
        active.press_j(false);
      }
    } else {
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
    if (!std::isfinite(seconds)) {
      return make_scc_result(false, {"[scc] Seek time must be finite."});
    }
    auto &active =
        preview_sequence_mode_ ? sequence_transport_ : source_transport_;
    const double clamped = std::clamp(seconds, 0.0, 86400.0);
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
      } else if (v == "1920x1200" || v == "1200p") {
        settings_.export_config.width = 1920;
        settings_.export_config.height = 1200;
      } else if (v == "1440p") {
        settings_.export_config.width = 2560;
        settings_.export_config.height = 1440;
      } else if (v == "4k") {
        settings_.export_config.width = 3840;
        settings_.export_config.height = 2160;
      } else {
        return make_scc_result(
            false,
            {"[scc] Resolution must be 720p, 1080p, 1920x1200, 1440p, or 4k."});
      }
    } else if (key == "fps") {
      if (v == "24" || v == "30" || v == "60") {
        settings_.export_config.fps = std::stoi(v);
      } else {
        return make_scc_result(false, {"[scc] FPS must be 24, 30, or 60."});
      }
    } else if (key == "audio") {
      if (v == "on" || v == "1" || v == "true") {
        settings_.export_config.include_game_audio = true;
      } else if (v == "off" || v == "0" || v == "false") {
        settings_.export_config.include_game_audio = false;
      } else {
        return make_scc_result(
            false, {"[scc] Audio must be on/off (or true/false, 1/0)."});
      }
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
      logger->flush_on(spdlog::level::warn);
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
  apply_workspace_from_settings(false);
    if (rescan_controlmap_fn_) {
      auto fresh = rescan_controlmap_fn_();
      if (!fresh.empty()) {
        game_key_bindings_ = std::move(fresh);
      }
    }
    refresh_conflict_cache();
    load_profiles();
    loaded_replay_take_id_.clear();
    loaded_replay_buffer_.reset();
    scan_takes_directory();
    scan_exports_directory();
    refresh_storage_status();
    status_banner_ = "Reloaded INI settings, ControlMap, profiles, and takes.";
    return make_scc_result(
        true,
        {"[scc] Reloaded INI, ControlMap, " + std::to_string(profiles_.size()) +
         " profiles, and " + std::to_string(takes_.size()) + " takes."});
  }

  SccResult DirectorUI::scc_keys(std::string_view subcmd,
                                 std::string_view arg) {
    if (subcmd == "reset") {
      char before_buf[192]{};
      std::snprintf(
          before_buf, sizeof(before_buf),
          "Before: ignoreKBM=%s enabled=0x%08X missing=0x%08X freeCam=%s blocking=%s",
          live_telemetry_.controlmap_ignore_kbm ? "TRUE" : "false",
          static_cast<unsigned int>(live_telemetry_.controlmap_enabled_bits),
          static_cast<unsigned int>(live_telemetry_.controlmap_missing_bits),
          live_telemetry_.engine_freecam_active ? "ON" : "off",
          is_live_camera_active_any() ? "ON" : "off");
      if (force_reset_controls_fn_) {
        force_reset_controls_fn_("ConsoleSccReset", true);
      } else {
        exit_live_cam_completely();
        notify_controls_reset_toast("ConsoleSccReset");
      }
      return make_scc_result(
          true,
          {"[scc] Emergency reset complete: panel closed, Blocking Mode OFF, "
           "FreeCam exited, ControlMap restored (Ctrl+Shift+F12).",
           std::string{"[scc] "} + before_buf});
    }

    if (subcmd == "diag") {
      if (request_input_diag_fn_) {
        request_input_diag_fn_();
      }
      char l1[192]{};
      char l2[192]{};
      std::snprintf(
          l1, sizeof(l1),
          "[scc] Input & ControlMap Diagnostics: valid=%s ignoreKBM=%s "
          "enabled=0x%08X missing=0x%08X",
          live_telemetry_.controlmap_valid ? "YES" : "NO",
          live_telemetry_.controlmap_ignore_kbm ? "TRUE" : "false",
          static_cast<unsigned int>(live_telemetry_.controlmap_enabled_bits),
          static_cast<unsigned int>(live_telemetry_.controlmap_missing_bits));
      std::snprintf(
          l2, sizeof(l2),
          "[scc] Overlay: panel=%s op=%s liveCam=%s blockDesired=%s "
          "freeCam=%s textEntry=%d heals=%u resets=%u",
          panel_open_ref_ ? "OPEN" : "closed",
          op_state_.active ? "ON" : "off",
          live_camera_preview_ ? "ON" : "off",
          live_telemetry_.block_kbm_desired ? "YES" : "no",
          live_telemetry_.engine_freecam_active ? "ON" : "off",
          static_cast<int>(live_telemetry_.text_entry_count),
          static_cast<unsigned int>(live_telemetry_.watchdog_heal_count),
          static_cast<unsigned int>(live_telemetry_.manual_reset_count));
      return make_scc_result(
          true, {l1, l2, "[scc] Panic reset: Ctrl+Shift+F12 or 'sccreset'."});
    }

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
      auto fresh = rescan_controlmap_fn_();
      if (!fresh.empty()) {
        game_key_bindings_ = std::move(fresh);
      }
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
