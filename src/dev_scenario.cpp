#include "skyrim_cinema/dev_scenario.h"

#include <nlohmann/json.hpp>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace skyrim_cinema {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxScenarioBytes = 512ULL * 1024ULL;
constexpr std::size_t kMaxKeyframes = 256ULL;

void check_sc(bool cond, const std::string& msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

bool has_safe_utf8_text(std::string_view text) noexcept {
  for (const unsigned char ch : std::string_view{text}) {
    if (ch < 0x20U || ch == 0x7FU) {
      return false;
    }
  }
  return true;
}

bool is_safe_save_spec(std::string_view spec) noexcept {
  if (spec.empty()) {
    return true;
  }
  if (spec.size() > 160U || !has_safe_utf8_text(spec)) {
    return false;
  }
  if (spec.find('/') != std::string_view::npos ||
      spec.find('\\') != std::string_view::npos ||
      spec.find("..") != std::string_view::npos) {
    return false;
  }
  return true;
}

float parse_finite_float(const Json& obj, const char* key, float fallback) {
  if (!obj.contains(key)) {
    return fallback;
  }
  const auto& v = obj.at(key);
  check_sc(v.is_number(), std::string{"Field '"} + key + "' must be a number.");
  const double d = v.get<double>();
  check_sc(std::isfinite(d), std::string{"Field '"} + key + "' must be finite.");
  return static_cast<float>(d);
}

Vector3 parse_vec3(const Json& obj, const char* key) {
  if (!obj.contains(key)) {
    return Vector3{};
  }
  const auto& arr = obj.at(key);
  check_sc(arr.is_array() && arr.size() == 3U,
           std::string{"Field '"} + key + "' must be a 3-element array.");
  Vector3 out{};
  const double x = arr[0].get<double>();
  const double y = arr[1].get<double>();
  const double z = arr[2].get<double>();
  check_sc(std::isfinite(x) && std::isfinite(y) && std::isfinite(z),
           std::string{"Field '"} + key + "' entries must be finite.");
  out.x = static_cast<float>(x);
  out.y = static_cast<float>(y);
  out.z = static_cast<float>(z);
  return out;
}

float lerpf(float a, float b, float t) noexcept {
  return a + (b - a) * t;
}

Vector3 lerp_vec3(const Vector3& a, const Vector3& b, float t) noexcept {
  return Vector3{lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t)};
}

int shot_category_rank(std::string_view cat) noexcept {
  if (cat == "scale") {
    return 0;
  }
  if (cat == "moves") {
    return 1;
  }
  if (cat == "lens") {
    return 2;
  }
  if (cat == "special") {
    return 3;
  }
  if (cat == "multicam") {
    return 4;
  }
  return 5;
}

bool is_valid_shot_category(std::string_view cat) noexcept {
  return cat == "scale" || cat == "moves" || cat == "lens" ||
         cat == "special" || cat == "multicam" || cat == "general";
}

bool is_valid_rig_anchor(std::string_view anchor) noexcept {
  return anchor.empty() || anchor == "scene_origin" || anchor == "player" ||
         anchor == "actor_a" || anchor == "actor_b" ||
         anchor == "midpoint" || anchor == "player_pov" ||
         anchor == "actor_b_pov";
}

bool is_valid_rig_motion(std::string_view motion) noexcept {
  return motion.empty() || motion == "fixed" || motion == "follow" ||
         motion == "dolly" || motion == "orbit" ||
         motion == "panorama_360" || motion == "whip_pan";
}

} // namespace

DevScenario load_dev_scenario(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  check_sc(file.is_open(),
           "Cannot open DEV scenario file: " + path.string());
  std::string text(kMaxScenarioBytes + 1U, '\0');
  file.read(text.data(), static_cast<std::streamsize>(text.size()));
  check_sc(!file.bad(), "Failed reading DEV scenario file.");
  text.resize(static_cast<std::size_t>(file.gcount()));
  check_sc(text.size() <= kMaxScenarioBytes,
           "DEV scenario file exceeds 512 KiB limit.");

  const Json root = Json::parse(text);
  check_sc(root.is_object(), "DEV scenario JSON root must be an object.");

  DevScenario out;
  if (root.contains("id")) {
    check_sc(root.at("id").is_string(), "'id' must be a string.");
    out.id = root.at("id").get<std::string>();
    check_sc(!out.id.empty() && out.id.size() <= 64U &&
                 is_safe_save_spec(out.id),
             "Invalid scenario 'id'.");
  } else {
    out.id = path.stem().string();
  }

  if (root.contains("category")) {
    check_sc(root.at("category").is_string(), "'category' must be a string.");
    out.category = root.at("category").get<std::string>();
    check_sc(is_valid_shot_category(out.category),
             "Unsupported scenario 'category'.");
  }

  if (root.contains("description")) {
    check_sc(root.at("description").is_string(),
             "'description' must be a string.");
    out.description = root.at("description").get<std::string>();
    check_sc(has_safe_utf8_text(out.description) &&
                 out.description.size() <= 240U,
             "Invalid scenario 'description'.");
  }

  if (root.contains("name")) {
    check_sc(root.at("name").is_string(), "'name' must be a string.");
    out.name = root.at("name").get<std::string>();
    check_sc(has_safe_utf8_text(out.name) && out.name.size() <= 128U,
             "Invalid scenario 'name'.");
  }
  if (out.name.empty()) {
    out.name = path.stem().string();
  }

  if (root.contains("autoload_save")) {
    check_sc(root.at("autoload_save").is_string(),
             "'autoload_save' must be a string.");
    out.autoload_save = root.at("autoload_save").get<std::string>();
    check_sc(is_safe_save_spec(out.autoload_save),
             "Unsafe 'autoload_save' value (path separators or '..' forbidden).");
  }

  if (root.contains("profile_id")) {
    check_sc(root.at("profile_id").is_string(), "'profile_id' must be a string.");
    out.profile_id = root.at("profile_id").get<std::string>();
    check_sc(has_safe_utf8_text(out.profile_id) && out.profile_id.size() <= 64U,
             "Invalid 'profile_id'.");
  }

  if (root.contains("profile_file")) {
    check_sc(root.at("profile_file").is_string(),
             "'profile_file' must be a string.");
    out.profile_file = root.at("profile_file").get<std::string>();
    check_sc(has_safe_utf8_text(out.profile_file) &&
                 out.profile_file.size() <= 260U,
             "Invalid 'profile_file'.");
  }

  if (root.contains("selected_rig")) {
    check_sc(root.at("selected_rig").is_number_integer(),
             "'selected_rig' must be an integer.");
    out.selected_rig = root.at("selected_rig").get<int>();
    check_sc(out.selected_rig >= 0 &&
                 out.selected_rig < static_cast<int>(kMaxProfileRigs),
             "'selected_rig' must be in [0, 3].");
  }

  if (root.contains("rig_anchor")) {
    check_sc(root.at("rig_anchor").is_string(),
             "'rig_anchor' must be a string.");
    out.rig_anchor = root.at("rig_anchor").get<std::string>();
    check_sc(is_valid_rig_anchor(out.rig_anchor),
             "Unsupported 'rig_anchor' value.");
  }

  if (root.contains("rig_motion")) {
    check_sc(root.at("rig_motion").is_string(),
             "'rig_motion' must be a string.");
    out.rig_motion = root.at("rig_motion").get<std::string>();
    check_sc(is_valid_rig_motion(out.rig_motion),
             "Unsupported 'rig_motion' value.");
  }

  if (root.contains("initial_offset")) {
    out.initial_offset = parse_vec3(root, "initial_offset");
    out.has_initial_offset = true;
  }

  if (root.contains("initial_rotation_deg")) {
    out.initial_rotation_deg = parse_vec3(root, "initial_rotation_deg");
    out.has_initial_rotation = true;
  }

  out.initial_roll_deg = parse_finite_float(root, "initial_roll_deg", 0.0F);
  check_sc(out.initial_roll_deg >= -45.0F && out.initial_roll_deg <= 45.0F,
           "'initial_roll_deg' must be in [-45.0, 45.0].");

  if (root.contains("walkable_follow")) {
    check_sc(root.at("walkable_follow").is_boolean(),
             "'walkable_follow' must be boolean.");
    out.walkable_follow = root.at("walkable_follow").get<bool>();
  }
  if (root.contains("player_pov_free")) {
    check_sc(root.at("player_pov_free").is_boolean(),
             "'player_pov_free' must be boolean.");
    out.player_pov_free = root.at("player_pov_free").get<bool>();
  }
  if (root.contains("initial_pov")) {
    check_sc(root.at("initial_pov").is_string(),
             "'initial_pov' must be a string.");
    out.initial_pov = root.at("initial_pov").get<std::string>();
    check_sc(out.initial_pov.empty() || out.initial_pov == "first_person" ||
                 out.initial_pov == "third_person",
             "'initial_pov' must be '', 'first_person', or 'third_person'.");
  }
  if (root.contains("hide_game_hud_on_rec")) {
    check_sc(root.at("hide_game_hud_on_rec").is_boolean(),
             "'hide_game_hud_on_rec' must be boolean.");
    out.hide_game_hud_on_rec = root.at("hide_game_hud_on_rec").get<bool>();
  }
  if (root.contains("sync_first_person_fov")) {
    check_sc(root.at("sync_first_person_fov").is_boolean(),
             "'sync_first_person_fov' must be boolean.");
    out.sync_first_person_fov = root.at("sync_first_person_fov").get<bool>();
  }
  if (root.contains("pov_override_fov")) {
    check_sc(root.at("pov_override_fov").is_boolean(),
             "'pov_override_fov' must be boolean.");
    out.pov_override_fov = root.at("pov_override_fov").get<bool>();
  }
  if (root.contains("live_camera_preview")) {
    check_sc(root.at("live_camera_preview").is_boolean(),
             "'live_camera_preview' must be boolean.");
    out.live_camera_preview = root.at("live_camera_preview").get<bool>();
  }
  if (root.contains("lens_fx_enabled")) {
    check_sc(root.at("lens_fx_enabled").is_boolean(),
             "'lens_fx_enabled' must be boolean.");
    out.lens_fx_enabled = root.at("lens_fx_enabled").get<bool>();
  }
  if (root.contains("auto_focus")) {
    check_sc(root.at("auto_focus").is_boolean(),
             "'auto_focus' must be boolean.");
    out.auto_focus = root.at("auto_focus").get<bool>();
  }
  if (root.contains("auto_queue_take_to_timeline")) {
    check_sc(root.at("auto_queue_take_to_timeline").is_boolean(),
             "'auto_queue_take_to_timeline' must be boolean.");
    out.auto_queue_take_to_timeline =
        root.at("auto_queue_take_to_timeline").get<bool>();
  }

  out.initial_focal_length_mm =
      parse_finite_float(root, "initial_focal_length_mm", 0.0F);
  check_sc(out.initial_focal_length_mm == 0.0F ||
               (out.initial_focal_length_mm >= kMinFocalLengthMm &&
                out.initial_focal_length_mm <= kMaxFocalLengthMm),
           "'initial_focal_length_mm' must be 0 or in [8, 200].");

  out.initial_focus_distance =
      parse_finite_float(root, "initial_focus_distance", 220.0F);
  check_sc(out.initial_focus_distance >= 15.0F &&
               out.initial_focus_distance <= 4000.0F,
           "'initial_focus_distance' must be in [15, 4000].");

  out.initial_f_stop = parse_finite_float(root, "initial_f_stop", 4.0F);
  check_sc(out.initial_f_stop >= 1.4F && out.initial_f_stop <= 16.0F,
           "'initial_f_stop' must be in [1.4, 16.0].");

  if (root.contains("take_label")) {
    check_sc(root.at("take_label").is_string(), "'take_label' must be a string.");
    out.take_label = root.at("take_label").get<std::string>();
    check_sc(has_safe_utf8_text(out.take_label) && out.take_label.size() <= 120U,
             "Invalid 'take_label'.");
  }

  if (root.contains("export_filename")) {
    check_sc(root.at("export_filename").is_string(),
             "'export_filename' must be a string.");
    out.export_filename = root.at("export_filename").get<std::string>();
    check_sc(is_safe_save_spec(out.export_filename) &&
                 out.export_filename.size() <= 180U,
             "Invalid 'export_filename'.");
  }

  if (root.contains("resolution")) {
    check_sc(root.at("resolution").is_string(), "'resolution' must be a string.");
    out.resolution_preset = root.at("resolution").get<std::string>();
    check_sc(out.resolution_preset == "720p" ||
                 out.resolution_preset == "1080p" ||
                 out.resolution_preset == "1920x1200" ||
                 out.resolution_preset == "1440p" ||
                 out.resolution_preset == "4k",
             "Unsupported 'resolution' preset.");
  }

  out.master_fade_in_sec =
      parse_finite_float(root, "master_fade_in_sec", 0.0F);
  out.master_fade_out_sec =
      parse_finite_float(root, "master_fade_out_sec", 0.0F);
  check_sc(out.master_fade_in_sec >= 0.0F && out.master_fade_in_sec <= 3.0F &&
               out.master_fade_out_sec >= 0.0F &&
               out.master_fade_out_sec <= 3.0F,
           "Master fades must be in [0.0, 3.0] seconds.");

  if (root.contains("lower_third_text")) {
    check_sc(root.at("lower_third_text").is_string(),
             "'lower_third_text' must be a string.");
    out.lower_third_text = root.at("lower_third_text").get<std::string>();
    check_sc(has_safe_utf8_text(out.lower_third_text) &&
                 out.lower_third_text.size() <= 120U,
             "Invalid 'lower_third_text'.");
  }

  if (root.contains("lower_third_subtitle")) {
    check_sc(root.at("lower_third_subtitle").is_string(),
             "'lower_third_subtitle' must be a string.");
    out.lower_third_subtitle =
        root.at("lower_third_subtitle").get<std::string>();
    check_sc(has_safe_utf8_text(out.lower_third_subtitle) &&
                 out.lower_third_subtitle.size() <= 120U,
             "Invalid 'lower_third_subtitle'.");
  }

  out.lower_third_start_sec =
      parse_finite_float(root, "lower_third_start_sec", 0.0F);
  check_sc(out.lower_third_start_sec >= 0.0F &&
               out.lower_third_start_sec <= 120.0F,
           "'lower_third_start_sec' must be in [0.0, 120.0].");

  out.lower_third_duration_sec =
      parse_finite_float(root, "lower_third_duration_sec", 3.5F);
  check_sc(out.lower_third_duration_sec >= 0.5F &&
               out.lower_third_duration_sec <= 15.0F,
           "'lower_third_duration_sec' must be in [0.5, 15.0].");

  out.lower_third_fade_sec =
      parse_finite_float(root, "lower_third_fade_sec", 0.35F);
  check_sc(out.lower_third_fade_sec >= 0.0F &&
               out.lower_third_fade_sec <= 3.0F,
           "'lower_third_fade_sec' must be in [0.0, 3.0].");

  if (root.contains("lower_third_position")) {
    check_sc(root.at("lower_third_position").is_number_integer(),
             "'lower_third_position' must be an integer.");
    out.lower_third_position = root.at("lower_third_position").get<int>();
    check_sc(out.lower_third_position >= 0 && out.lower_third_position <= 8,
             "'lower_third_position' must be in [0, 8].");
  }

  out.lower_third_offset_x_pct =
      parse_finite_float(root, "lower_third_offset_x_pct", 0.0F);
  check_sc(out.lower_third_offset_x_pct >= -45.0F &&
               out.lower_third_offset_x_pct <= 45.0F,
           "'lower_third_offset_x_pct' must be in [-45.0, 45.0].");

  out.lower_third_offset_y_pct =
      parse_finite_float(root, "lower_third_offset_y_pct", 0.0F);
  check_sc(out.lower_third_offset_y_pct >= -45.0F &&
               out.lower_third_offset_y_pct <= 45.0F,
           "'lower_third_offset_y_pct' must be in [-45.0, 45.0].");

  out.lower_third_scale =
      parse_finite_float(root, "lower_third_scale", 1.0F);
  check_sc(out.lower_third_scale >= 0.6F && out.lower_third_scale <= 2.0F,
           "'lower_third_scale' must be in [0.6, 2.0].");

  out.lower_third_box_opacity =
      parse_finite_float(root, "lower_third_box_opacity", 0.72F);
  check_sc(out.lower_third_box_opacity >= 0.0F &&
               out.lower_third_box_opacity <= 1.0F,
           "'lower_third_box_opacity' must be in [0.0, 1.0].");

  if (root.contains("lower_third_accent_theme")) {
    check_sc(root.at("lower_third_accent_theme").is_number_integer(),
             "'lower_third_accent_theme' must be an integer.");
    out.lower_third_accent_theme =
        root.at("lower_third_accent_theme").get<int>();
    check_sc(out.lower_third_accent_theme >= 0 &&
                 out.lower_third_accent_theme <= 3,
             "'lower_third_accent_theme' must be in [0, 3].");
  }

  if (root.contains("lower_third_safe_margin")) {
    check_sc(root.at("lower_third_safe_margin").is_boolean(),
             "'lower_third_safe_margin' must be a boolean.");
    out.lower_third_safe_margin =
        root.at("lower_third_safe_margin").get<bool>();
  }

  if (root.contains("keyframes")) {
    const auto& kfs = root.at("keyframes");
    check_sc(kfs.is_array() && kfs.size() <= kMaxKeyframes,
             "'keyframes' must be an array (max 256).");
    for (const auto& item : kfs) {
      check_sc(item.is_object(), "Each keyframe entry must be an object.");
      DevScenarioKeyframe kf;
      check_sc(item.contains("time_sec") && item.at("time_sec").is_number(),
               "Keyframe requires numeric 'time_sec'.");
      kf.time_sec = item.at("time_sec").get<double>();
      check_sc(std::isfinite(kf.time_sec) && kf.time_sec >= 0.0,
               "Keyframe 'time_sec' must be finite and >= 0.");
      kf.offset_delta = parse_vec3(item, "offset_delta");
      kf.rotation_delta_deg = parse_vec3(item, "rotation_delta_deg");
      kf.focal_length_mm = parse_finite_float(item, "focal_length_mm", 0.0F);
      check_sc(kf.focal_length_mm == 0.0F ||
                   (kf.focal_length_mm >= kMinFocalLengthMm &&
                    kf.focal_length_mm <= kMaxFocalLengthMm),
               "Keyframe 'focal_length_mm' must be 0 or in [8, 200].");
      kf.focus_distance = parse_finite_float(item, "focus_distance", 0.0F);
      check_sc(kf.focus_distance == 0.0F ||
                   (kf.focus_distance >= 15.0F &&
                    kf.focus_distance <= 4000.0F),
               "Keyframe 'focus_distance' must be 0 or in [15, 4000].");
      kf.f_stop = parse_finite_float(item, "f_stop", 0.0F);
      check_sc(kf.f_stop == 0.0F || (kf.f_stop >= 1.4F && kf.f_stop <= 16.0F),
               "Keyframe 'f_stop' must be 0 or in [1.4, 16.0].");
      if (item.contains("switch_rig_index")) {
        check_sc(item.at("switch_rig_index").is_number_integer(),
                 "Keyframe 'switch_rig_index' must be an integer.");
        kf.switch_rig_index = item.at("switch_rig_index").get<int>();
        check_sc(kf.switch_rig_index >= -1 &&
                     kf.switch_rig_index < static_cast<int>(kMaxProfileRigs),
                 "Keyframe 'switch_rig_index' must be in [-1, 3].");
      }
      if (item.contains("easing")) {
        check_sc(item.at("easing").is_string(),
                 "Keyframe 'easing' must be a string.");
        const std::string e_str = item.at("easing").get<std::string>();
        if (e_str == "smoothstep") {
          kf.easing = KeyframeEasing::smoothstep;
        } else if (e_str == "linear") {
          kf.easing = KeyframeEasing::linear;
        } else if (e_str == "ease_in_out") {
          kf.easing = KeyframeEasing::ease_in_out;
        } else if (e_str == "whip_snap") {
          kf.easing = KeyframeEasing::whip_snap;
        } else if (e_str == "hold") {
          kf.easing = KeyframeEasing::hold;
        } else {
          check_sc(false,
                   "Unsupported keyframe 'easing' (expected smoothstep, linear, "
                   "ease_in_out, whip_snap, or hold).");
        }
      }
      kf.roll_deg = parse_finite_float(item, "roll_deg", 0.0F);
      check_sc(kf.roll_deg >= -45.0F && kf.roll_deg <= 45.0F,
               "Keyframe 'roll_deg' must be in [-45.0, 45.0].");
      if (item.contains("pov_snap")) {
        check_sc(item.at("pov_snap").is_string(),
                 "Keyframe 'pov_snap' must be a string.");
        kf.pov_snap = item.at("pov_snap").get<std::string>();
        check_sc(kf.pov_snap.empty() || kf.pov_snap == "first_person" ||
                     kf.pov_snap == "third_person",
                 "Keyframe 'pov_snap' must be '', 'first_person', or 'third_person'.");
      }
      out.keyframes.push_back(kf);
    }
    std::stable_sort(out.keyframes.begin(), out.keyframes.end(),
                     [](const DevScenarioKeyframe& a,
                        const DevScenarioKeyframe& b) {
                       return a.time_sec < b.time_sec;
                     });
  }

  return out;
}

float apply_keyframe_easing(KeyframeEasing easing, float u) noexcept {
  const float t = std::clamp(u, 0.0F, 1.0F);
  switch (easing) {
  case KeyframeEasing::linear:
    return t;
  case KeyframeEasing::ease_in_out:
    return (t < 0.5F) ? (4.0F * t * t * t)
                      : (1.0F - 0.5F * std::pow(-2.0F * t + 2.0F, 3.0F));
  case KeyframeEasing::whip_snap:
    return (t < 0.5F) ? (16.0F * t * t * t * t * t)
                      : (1.0F - 0.5F * std::pow(-2.0F * t + 2.0F, 5.0F));
  case KeyframeEasing::hold:
    return (t >= 1.0F) ? 1.0F : 0.0F;
  case KeyframeEasing::smoothstep:
  default:
    return t * t * (3.0F - 2.0F * t);
  }
}

void evaluate_dev_scenario_at(const DevScenario& scenario,
                              double elapsed_sec,
                              const CameraRig& baseline_rig,
                              CameraRig& io_rig,
                              LensSettings& io_lens,
                              int& io_rig_index,
                              std::string* out_pov_snap,
                              bool* out_fast_damping) noexcept {
  if (out_pov_snap != nullptr) {
    out_pov_snap->clear();
  }
  if (out_fast_damping != nullptr) {
    *out_fast_damping = false;
  }
  if (scenario.keyframes.empty()) {
    return;
  }

  const std::size_t count = scenario.keyframes.size();
  std::vector<float> eff_focal(count);
  std::vector<float> eff_focus(count);
  std::vector<float> eff_fstop(count);
  std::vector<bool> has_focal(count);

  float cur_focal =
      (scenario.initial_focal_length_mm >= kMinFocalLengthMm)
          ? scenario.initial_focal_length_mm
          : fov_deg_to_focal_length_mm(baseline_rig.fov_degrees);
  bool cur_has_focal = (scenario.initial_focal_length_mm >= kMinFocalLengthMm);
  float cur_focus = scenario.initial_focus_distance;
  float cur_fstop = scenario.initial_f_stop;

  for (std::size_t i = 0; i < count; ++i) {
    const auto& k = scenario.keyframes[i];
    if (k.focal_length_mm >= kMinFocalLengthMm) {
      cur_focal = k.focal_length_mm;
      cur_has_focal = true;
    }
    if (k.focus_distance >= 15.0F) {
      cur_focus = k.focus_distance;
    }
    if (k.f_stop >= 1.4F) {
      cur_fstop = k.f_stop;
    }
    eff_focal[i] = cur_focal;
    eff_focus[i] = cur_focus;
    eff_fstop[i] = cur_fstop;
    has_focal[i] = cur_has_focal;
  }

  // Latest rig switch & one-shot POV snap active at elapsed_sec
  int desired_rig = io_rig_index;
  for (std::size_t i = 0; i < count; ++i) {
    if (scenario.keyframes[i].time_sec <= elapsed_sec) {
      if (scenario.keyframes[i].switch_rig_index >= 0) {
        desired_rig = scenario.keyframes[i].switch_rig_index;
      }
      if (out_pov_snap != nullptr && !scenario.keyframes[i].pov_snap.empty()) {
        *out_pov_snap = scenario.keyframes[i].pov_snap;
      }
    }
  }
  io_rig_index = desired_rig;

  std::size_t lo = 0;
  std::size_t hi = 0;
  if (elapsed_sec <= scenario.keyframes.front().time_sec) {
    lo = hi = 0;
  } else if (elapsed_sec >= scenario.keyframes.back().time_sec) {
    lo = hi = count - 1U;
  } else {
    for (std::size_t i = 0; i + 1U < count; ++i) {
      if (elapsed_sec >= scenario.keyframes[i].time_sec &&
          elapsed_sec <= scenario.keyframes[i + 1U].time_sec) {
        lo = i;
        hi = i + 1U;
        break;
      }
    }
  }

  const auto& ka = scenario.keyframes[lo];
  const auto& kb = scenario.keyframes[hi];
  if (out_fast_damping != nullptr) {
    *out_fast_damping = (kb.easing == KeyframeEasing::whip_snap);
  }

  float u = 0.0F;
  if (hi > lo) {
    const double span = kb.time_sec - ka.time_sec;
    if (span > 1e-6) {
      const float t = static_cast<float>(
          std::clamp((elapsed_sec - ka.time_sec) / span, 0.0, 1.0));
      u = apply_keyframe_easing(kb.easing, t);
    }
  }

  const Vector3 d_off = lerp_vec3(ka.offset_delta, kb.offset_delta, u);
  const Vector3 d_rot =
      lerp_vec3(ka.rotation_delta_deg, kb.rotation_delta_deg, u);

  io_rig.offset = Vector3{baseline_rig.offset.x + d_off.x,
                          baseline_rig.offset.y + d_off.y,
                          baseline_rig.offset.z + d_off.z};
  float roll_deg = baseline_rig.rotation_degrees.y + d_rot.y;
  if (std::abs(ka.roll_deg) > 1e-4F || std::abs(kb.roll_deg) > 1e-4F) {
    roll_deg = std::clamp(lerpf(ka.roll_deg, kb.roll_deg, u), -45.0F, 45.0F);
  }
  io_rig.rotation_degrees = Vector3{baseline_rig.rotation_degrees.x + d_rot.x,
                                    roll_deg,
                                    baseline_rig.rotation_degrees.z + d_rot.z};

  if (has_focal[lo] || has_focal[hi]) {
    const float f_mm = lerpf(eff_focal[lo], eff_focal[hi], u);
    io_rig.fov_degrees = focal_length_mm_to_fov_deg(f_mm);
  }
  io_lens.focus_distance = lerpf(eff_focus[lo], eff_focus[hi], u);
  io_lens.f_stop = lerpf(eff_fstop[lo], eff_fstop[hi], u);
}

std::vector<DevScenario> load_shot_library(
    const std::filesystem::path& shots_dir) {
  std::vector<DevScenario> shots;
  std::error_code ec;
  if (!std::filesystem::is_directory(shots_dir, ec) || ec) {
    return shots;
  }
  for (const auto& entry :
       std::filesystem::directory_iterator(shots_dir, ec)) {
    if (ec || !entry.is_regular_file(ec) || entry.path().extension() != L".json") {
      continue;
    }
    try {
      shots.push_back(load_dev_scenario(entry.path()));
    } catch (const std::exception&) {
    }
  }
  std::sort(shots.begin(), shots.end(),
            [](const DevScenario& a, const DevScenario& b) {
              const int ra = shot_category_rank(a.category);
              const int rb = shot_category_rank(b.category);
              if (ra != rb) {
                return ra < rb;
              }
              return a.id < b.id;
            });
  return shots;
}

const char* keyframe_easing_to_string(KeyframeEasing easing) noexcept {
  switch (easing) {
  case KeyframeEasing::linear:
    return "linear";
  case KeyframeEasing::ease_in_out:
    return "ease_in_out";
  case KeyframeEasing::whip_snap:
    return "whip_snap";
  case KeyframeEasing::hold:
    return "hold";
  case KeyframeEasing::smoothstep:
  default:
    return "smoothstep";
  }
}

std::string sanitize_shot_id(std::string_view raw) {
  std::string out;
  bool prev_us = false;
  for (const char raw_ch : raw) {
    if (raw_ch >= 'a' && raw_ch <= 'z') {
      out.push_back(raw_ch);
      prev_us = false;
    } else if (raw_ch >= 'A' && raw_ch <= 'Z') {
      out.push_back(static_cast<char>(raw_ch - 'A' + 'a'));
      prev_us = false;
    } else if (raw_ch >= '0' && raw_ch <= '9') {
      out.push_back(raw_ch);
      prev_us = false;
    } else if (!prev_us && !out.empty()) {
      out.push_back('_');
      prev_us = true;
    }
  }
  while (!out.empty() && out.back() == '_') {
    out.pop_back();
  }
  if (out.size() > 48U) {
    out.resize(48U);
    while (!out.empty() && out.back() == '_') {
      out.pop_back();
    }
  }
  if (out.empty()) {
    return "custom_shot";
  }
  return out;
}

void save_dev_scenario(const DevScenario& scenario,
                       const std::filesystem::path& path) {
  check_sc(!path.empty(), "Cannot save shot scenario to an empty path.");
  const std::string resolved_id =
      scenario.id.empty() ? sanitize_shot_id(path.stem().string()) : scenario.id;
  check_sc(!resolved_id.empty() && resolved_id.size() <= 64U &&
               is_safe_save_spec(resolved_id),
           "Invalid scenario 'id' for save.");
  check_sc(is_valid_shot_category(scenario.category),
           "Unsupported scenario 'category' for save.");
  check_sc(has_safe_utf8_text(scenario.description) &&
               scenario.description.size() <= 240U,
           "Invalid scenario 'description' for save.");
  const std::string resolved_name =
      scenario.name.empty() ? resolved_id : scenario.name;
  check_sc(has_safe_utf8_text(resolved_name) && resolved_name.size() <= 128U,
           "Invalid scenario 'name' for save.");
  check_sc(is_safe_save_spec(scenario.autoload_save),
           "Invalid 'autoload_save' for save.");
  check_sc(has_safe_utf8_text(scenario.profile_id) &&
               scenario.profile_id.size() <= 64U,
           "Invalid 'profile_id' for save.");
  check_sc(has_safe_utf8_text(scenario.profile_file) &&
               scenario.profile_file.size() <= 260U,
           "Invalid 'profile_file' for save.");
  check_sc(scenario.selected_rig >= 0 &&
               scenario.selected_rig < static_cast<int>(kMaxProfileRigs),
           "'selected_rig' must be in [0, 3].");
  check_sc(is_valid_rig_anchor(scenario.rig_anchor),
           "Unsupported 'rig_anchor' for save.");
  check_sc(is_valid_rig_motion(scenario.rig_motion),
           "Unsupported 'rig_motion' for save.");
  check_sc(std::isfinite(scenario.initial_roll_deg) &&
               scenario.initial_roll_deg >= -45.0F &&
               scenario.initial_roll_deg <= 45.0F,
           "'initial_roll_deg' must be in [-45.0, 45.0].");
  check_sc(scenario.initial_pov.empty() ||
               scenario.initial_pov == "first_person" ||
               scenario.initial_pov == "third_person",
           "Invalid 'initial_pov' for save.");
  check_sc(scenario.initial_focal_length_mm == 0.0F ||
               (std::isfinite(scenario.initial_focal_length_mm) &&
                scenario.initial_focal_length_mm >= kMinFocalLengthMm &&
                scenario.initial_focal_length_mm <= kMaxFocalLengthMm),
           "Invalid 'initial_focal_length_mm' for save.");
  check_sc(std::isfinite(scenario.initial_focus_distance) &&
               scenario.initial_focus_distance >= 15.0F &&
               scenario.initial_focus_distance <= 4000.0F,
           "Invalid 'initial_focus_distance' for save.");
  check_sc(std::isfinite(scenario.initial_f_stop) &&
               scenario.initial_f_stop >= 1.4F &&
               scenario.initial_f_stop <= 16.0F,
           "Invalid 'initial_f_stop' for save.");
  check_sc(is_safe_save_spec(scenario.export_filename) &&
               scenario.export_filename.size() <= 180U,
           "Invalid 'export_filename' for save.");
  check_sc(scenario.keyframes.size() <= kMaxKeyframes,
           "Scenario exceeds max 256 keyframes.");

  Json root = Json::object();
  root["id"] = resolved_id;
  root["category"] = scenario.category;
  root["name"] = resolved_name;
  root["description"] = scenario.description;
  root["autoload_save"] = scenario.autoload_save;
  root["profile_id"] = scenario.profile_id;
  if (!scenario.profile_file.empty()) {
    root["profile_file"] = scenario.profile_file;
  }
  root["selected_rig"] = scenario.selected_rig;
  if (!scenario.rig_anchor.empty()) {
    root["rig_anchor"] = scenario.rig_anchor;
  }
  if (!scenario.rig_motion.empty()) {
    root["rig_motion"] = scenario.rig_motion;
  }
  if (scenario.has_initial_offset) {
    check_sc(std::isfinite(scenario.initial_offset.x) &&
                 std::isfinite(scenario.initial_offset.y) &&
                 std::isfinite(scenario.initial_offset.z),
             "Non-finite 'initial_offset'.");
    root["initial_offset"] = {scenario.initial_offset.x,
                              scenario.initial_offset.y,
                              scenario.initial_offset.z};
  }
  if (scenario.has_initial_rotation) {
    check_sc(std::isfinite(scenario.initial_rotation_deg.x) &&
                 std::isfinite(scenario.initial_rotation_deg.y) &&
                 std::isfinite(scenario.initial_rotation_deg.z),
             "Non-finite 'initial_rotation_deg'.");
    root["initial_rotation_deg"] = {scenario.initial_rotation_deg.x,
                                    scenario.initial_rotation_deg.y,
                                    scenario.initial_rotation_deg.z};
  }
  root["initial_roll_deg"] = scenario.initial_roll_deg;
  root["walkable_follow"] = scenario.walkable_follow;
  root["player_pov_free"] = scenario.player_pov_free;
  root["initial_pov"] = scenario.initial_pov;
  root["hide_game_hud_on_rec"] = scenario.hide_game_hud_on_rec;
  root["sync_first_person_fov"] = scenario.sync_first_person_fov;
  root["pov_override_fov"] = scenario.pov_override_fov;
  root["live_camera_preview"] = scenario.live_camera_preview;
  root["lens_fx_enabled"] = scenario.lens_fx_enabled;
  root["auto_focus"] = scenario.auto_focus;
  root["initial_focal_length_mm"] = scenario.initial_focal_length_mm;
  root["initial_focus_distance"] = scenario.initial_focus_distance;
  root["initial_f_stop"] = scenario.initial_f_stop;
  root["take_label"] = scenario.take_label;
  root["export_filename"] = scenario.export_filename;
  root["resolution"] = scenario.resolution_preset.empty()
                           ? std::string{"1080p"}
                           : scenario.resolution_preset;
  root["master_fade_in_sec"] = std::clamp(scenario.master_fade_in_sec, 0.0F, 3.0F);
  root["master_fade_out_sec"] = std::clamp(scenario.master_fade_out_sec, 0.0F, 3.0F);
  root["lower_third_text"] = scenario.lower_third_text;
  root["lower_third_subtitle"] = scenario.lower_third_subtitle;
  root["lower_third_start_sec"] = std::clamp(scenario.lower_third_start_sec, 0.0F, 120.0F);
  root["lower_third_duration_sec"] = std::clamp(scenario.lower_third_duration_sec, 0.5F, 15.0F);
  root["lower_third_fade_sec"] = std::clamp(scenario.lower_third_fade_sec, 0.0F, 3.0F);
  root["lower_third_position"] = std::clamp(scenario.lower_third_position, 0, 8);
  root["lower_third_offset_x_pct"] = std::clamp(scenario.lower_third_offset_x_pct, -45.0F, 45.0F);
  root["lower_third_offset_y_pct"] = std::clamp(scenario.lower_third_offset_y_pct, -45.0F, 45.0F);
  root["lower_third_scale"] = std::clamp(scenario.lower_third_scale, 0.6F, 2.0F);
  root["lower_third_box_opacity"] = std::clamp(scenario.lower_third_box_opacity, 0.0F, 1.0F);
  root["lower_third_accent_theme"] = std::clamp(scenario.lower_third_accent_theme, 0, 3);
  root["lower_third_safe_margin"] = scenario.lower_third_safe_margin;
  root["auto_queue_take_to_timeline"] = scenario.auto_queue_take_to_timeline;

  std::vector<DevScenarioKeyframe> sorted_kfs = scenario.keyframes;
  std::stable_sort(sorted_kfs.begin(), sorted_kfs.end(),
                   [](const DevScenarioKeyframe& a,
                      const DevScenarioKeyframe& b) {
                     return a.time_sec < b.time_sec;
                   });
  Json kfs = Json::array();
  for (const auto& kf : sorted_kfs) {
    check_sc(std::isfinite(kf.time_sec) && kf.time_sec >= 0.0,
             "Keyframe 'time_sec' must be finite and >= 0.");
    check_sc(std::isfinite(kf.roll_deg) && kf.roll_deg >= -45.0F &&
                 kf.roll_deg <= 45.0F,
             "Keyframe 'roll_deg' must be in [-45.0, 45.0].");
    check_sc(kf.focal_length_mm == 0.0F ||
                 (kf.focal_length_mm >= kMinFocalLengthMm &&
                  kf.focal_length_mm <= kMaxFocalLengthMm),
             "Keyframe 'focal_length_mm' invalid.");
    check_sc(kf.focus_distance == 0.0F ||
                 (kf.focus_distance >= 15.0F && kf.focus_distance <= 4000.0F),
             "Keyframe 'focus_distance' invalid.");
    check_sc(kf.f_stop == 0.0F || (kf.f_stop >= 1.4F && kf.f_stop <= 16.0F),
             "Keyframe 'f_stop' invalid.");
    check_sc(kf.switch_rig_index >= -1 &&
                 kf.switch_rig_index < static_cast<int>(kMaxProfileRigs),
             "Keyframe 'switch_rig_index' invalid.");
    check_sc(kf.pov_snap.empty() || kf.pov_snap == "first_person" ||
                 kf.pov_snap == "third_person",
             "Keyframe 'pov_snap' invalid.");

    Json item = Json::object();
    item["time_sec"] = kf.time_sec;
    item["offset_delta"] = {kf.offset_delta.x, kf.offset_delta.y, kf.offset_delta.z};
    item["rotation_delta_deg"] = {kf.rotation_delta_deg.x,
                                  kf.rotation_delta_deg.y,
                                  kf.rotation_delta_deg.z};
    item["focal_length_mm"] = kf.focal_length_mm;
    item["focus_distance"] = kf.focus_distance;
    item["f_stop"] = kf.f_stop;
    item["switch_rig_index"] = kf.switch_rig_index;
    item["easing"] = keyframe_easing_to_string(kf.easing);
    if (std::abs(kf.roll_deg) > 1e-4F) {
      item["roll_deg"] = kf.roll_deg;
    }
    if (!kf.pov_snap.empty()) {
      item["pov_snap"] = kf.pov_snap;
    }
    kfs.push_back(std::move(item));
  }
  root["keyframes"] = std::move(kfs);

  const std::string payload = root.dump(2) + "\n";
  check_sc(payload.size() <= kMaxScenarioBytes,
           "Serialized scenario exceeds 512 KiB limit.");

  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }
  const std::filesystem::path tmp_path(path.wstring() + L".tmp");
  HANDLE h = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    throw std::runtime_error("Cannot create temp shot file (Win32 error " +
                             std::to_string(GetLastError()) + ").");
  }
  DWORD written = 0;
  const BOOL wr_ok = WriteFile(h, payload.data(),
                               static_cast<DWORD>(payload.size()), &written,
                               nullptr);
  DWORD wr_err = wr_ok ? ERROR_SUCCESS : GetLastError();
  if (wr_err == ERROR_SUCCESS && written != payload.size()) {
    wr_err = ERROR_WRITE_FAULT;
  }
  if (wr_err == ERROR_SUCCESS && !FlushFileBuffers(h)) {
    wr_err = GetLastError();
  }
  if (!CloseHandle(h) && wr_err == ERROR_SUCCESS) {
    wr_err = GetLastError();
  }
  if (wr_err == ERROR_SUCCESS) {
    if (!MoveFileExW(tmp_path.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      wr_err = GetLastError();
    }
  }
  if (wr_err != ERROR_SUCCESS) {
    DeleteFileW(tmp_path.c_str());
    throw std::runtime_error("Cannot finalize shot file '" + path.string() +
                             "' (Win32 error " + std::to_string(wr_err) + ").");
  }
}

} // namespace skyrim_cinema
