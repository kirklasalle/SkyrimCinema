#include "skyrim_cinema/camera_operator.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace skyrim_cinema {
namespace {

constexpr double kPi = 3.14159265358979323846;

constexpr std::array<float, 22> kCinemaTStops = {{
    1.4F, 1.6F, 1.8F, 2.0F, 2.2F, 2.5F, 2.8F, 3.2F, 3.5F, 4.0F,  4.5F,
    5.0F, 5.6F, 6.3F, 7.1F, 8.0F, 9.0F, 10.0F, 11.0F, 13.0F, 14.0F, 16.0F,
}};

constexpr std::array<float, 24> kCinemaFocalLengthsMm = {{
    8.0F,  10.0F, 12.0F, 14.0F, 16.0F, 18.0F,  20.0F,  24.0F,
    28.0F, 32.0F, 35.0F, 40.0F, 45.0F, 50.0F,  58.0F,  65.0F,
    75.0F, 85.0F, 100.0F, 120.0F, 135.0F, 150.0F, 180.0F, 200.0F,
}};

[[nodiscard]] Vector3 camera_local_to_world(const SolvedCameraPose &pose,
                                            float local_right_x,
                                            float local_forward_y,
                                            float local_up_z) noexcept {
  // Skyrim camera heading: yaw_rad is CW from +Y; pitch_rad is + = looking down.
  const float cy = std::cos(pose.yaw_rad);
  const float sy = std::sin(pose.yaw_rad);
  const float cp = std::cos(pose.pitch_rad);
  const float sp = std::sin(pose.pitch_rad);

  // Basis vectors in Skyrim world coordinates (+X=East, +Y=North, +Z=Up)
  const Vector3 fwd{sy * cp, cy * cp, -sp};
  const Vector3 right{cy, -sy, 0.0F};
  const Vector3 up{sy * sp, cy * sp, cp};

  return Vector3{
      pose.position.x + right.x * local_right_x + fwd.x * local_forward_y +
          up.x * local_up_z,
      pose.position.y + right.y * local_right_x + fwd.y * local_forward_y +
          up.y * local_up_z,
      pose.position.z + right.z * local_right_x + fwd.z * local_forward_y +
          up.z * local_up_z,
  };
}

} // namespace

float step_f_stop(float current_f_stop, float steps) noexcept {
  const float safe_stop = std::isfinite(current_f_stop)
                              ? std::clamp(current_f_stop, 1.4F, 16.0F)
                              : 4.0F;
  if (!std::isfinite(steps) || std::abs(steps) < 1e-4F) {
    return safe_stop;
  }

  int best_idx = 0;
  float best_diff = std::abs(kCinemaTStops[0] - safe_stop);
  for (int i = 1; i < static_cast<int>(kCinemaTStops.size()); ++i) {
    const float diff =
        std::abs(kCinemaTStops[static_cast<std::size_t>(i)] - safe_stop);
    if (diff < best_diff) {
      best_diff = diff;
      best_idx = i;
    }
  }

  // Positive steps open aperture (lower f-number index); negative closes down.
  const int delta = static_cast<int>(std::llround(steps));
  const int next_idx = std::clamp(
      best_idx - delta, 0, static_cast<int>(kCinemaTStops.size()) - 1);
  return kCinemaTStops[static_cast<std::size_t>(next_idx)];
}

float focal_length_mm_to_fov_deg(float focal_mm) noexcept {
  const float mm = std::isfinite(focal_mm)
                       ? std::clamp(focal_mm, kMinFocalLengthMm,
                                    kMaxFocalLengthMm)
                       : 35.0F;
  const double fov_deg =
      2.0 * std::atan(18.0 / static_cast<double>(mm)) * (180.0 / kPi);
  return std::clamp(static_cast<float>(fov_deg), kMinLensFovDegrees,
                    kMaxLensFovDegrees);
}

float fov_deg_to_focal_length_mm(float fov_deg) noexcept {
  const float fov = std::isfinite(fov_deg)
                        ? std::clamp(fov_deg, kMinLensFovDegrees,
                                     kMaxLensFovDegrees)
                        : 60.0F;
  const double half_rad = 0.5 * static_cast<double>(fov) * (kPi / 180.0);
  const double tan_half = std::max(std::tan(half_rad), 1e-4);
  const double mm = 18.0 / tan_half;
  return std::clamp(static_cast<float>(mm), kMinFocalLengthMm,
                    kMaxFocalLengthMm);
}

float step_focal_length_mm(float current_focal_mm, float wheel_steps) noexcept {
  const float safe_mm = std::isfinite(current_focal_mm)
                            ? std::clamp(current_focal_mm, kMinFocalLengthMm,
                                         kMaxFocalLengthMm)
                            : 35.0F;
  if (!std::isfinite(wheel_steps) || std::abs(wheel_steps) < 1e-4F) {
    return safe_mm;
  }

  int best_idx = 0;
  float best_diff = std::abs(kCinemaFocalLengthsMm[0] - safe_mm);
  for (int i = 1; i < static_cast<int>(kCinemaFocalLengthsMm.size()); ++i) {
    const float diff = std::abs(
        kCinemaFocalLengthsMm[static_cast<std::size_t>(i)] - safe_mm);
    if (diff < best_diff) {
      best_diff = diff;
      best_idx = i;
    }
  }

  const int delta = static_cast<int>(std::llround(wheel_steps));
  const int next_idx = std::clamp(
      best_idx + delta, 0, static_cast<int>(kCinemaFocalLengthsMm.size()) - 1);
  return kCinemaFocalLengthsMm[static_cast<std::size_t>(next_idx)];
}

const char *focal_length_class_label(float focal_mm) noexcept {
  const float mm = std::isfinite(focal_mm) ? focal_mm : 35.0F;
  if (mm <= 16.0F) {
    return "Ultra-Wide";
  }
  if (mm <= 28.0F) {
    return "Wide";
  }
  if (mm <= 58.0F) {
    return "Standard";
  }
  if (mm <= 100.0F) {
    return "Portrait";
  }
  return "Telephoto";
}

const char *operator_wheel_mode_label(OperatorWheelMode mode) noexcept {
  switch (mode) {
  case OperatorWheelMode::focus:
    return "FOCUS";
  case OperatorWheelMode::stops:
    return "STOPS";
  case OperatorWheelMode::zoom:
    return "ZOOM";
  default:
    return "FOCUS";
  }
}

void step_camera_operator(CameraOperatorState &state, CameraRig &active_rig,
                          const CameraRig &baseline_rig,
                          const SolvedCameraPose &rig_world_pose,
                          const CameraOperatorInput &input,
                          float dt_sec,
                          CameraSlotLockState *active_lock) noexcept {
  const float dt =
      std::isfinite(dt_sec) ? std::clamp(dt_sec, 0.0F, 0.25F) : 0.016F;

  if (input.toggle_view_pressed) {
    state.view_mode = (state.view_mode == CameraViewMode::first_person)
                          ? CameraViewMode::third_person
                          : CameraViewMode::first_person;
  }

  if (input.toggle_lock_pressed && active_lock != nullptr) {
    active_lock->locked = !active_lock->locked;
    if (active_lock->locked) {
      active_lock->locked_world_pos = rig_world_pose.position;
      active_lock->locked_pitch_rad = rig_world_pose.pitch_rad;
      active_lock->locked_yaw_rad = rig_world_pose.yaw_rad;
    }
  }

  if (input.select_focus_mode_pressed) {
    state.wheel_mode = OperatorWheelMode::focus;
  }
  if (input.select_stops_mode_pressed) {
    state.wheel_mode = OperatorWheelMode::stops;
  }
  if (input.select_zoom_mode_pressed) {
    state.wheel_mode = OperatorWheelMode::zoom;
  }

  const bool is_locked = (active_lock != nullptr) && active_lock->locked;

  if (input.reset_rig_pressed && !is_locked) {
    active_rig.offset = baseline_rig.offset;
    active_rig.rotation_degrees = baseline_rig.rotation_degrees;
    active_rig.fov_degrees = baseline_rig.fov_degrees;
    state.wheel_mode = OperatorWheelMode::focus;
    state.lens = LensSettings{};
    state.observer = ObserverOrbitState{};
    if (active_lock != nullptr) {
      *active_lock = CameraSlotLockState{};
    }
    return;
  }

  // Move rig offset using WASD + Space/C (along active screen yaw)
  const float move_f =
      std::isfinite(input.move_forward) ? input.move_forward : 0.0F;
  const float move_r =
      std::isfinite(input.move_right) ? input.move_right : 0.0F;
  const float move_u = std::isfinite(input.move_up) ? input.move_up : 0.0F;

  if (!is_locked && (std::abs(move_f) > 1e-4F || std::abs(move_r) > 1e-4F ||
                     std::abs(move_u) > 1e-4F)) {
    const float speed_mult =
        input.ctrl_held ? 0.30F : (input.alt_held ? 2.50F : 1.0F);
    const float dist = 180.0F * speed_mult * dt;

    // Align movement relative to active screen yaw (observer in 3P, rig in 1P)
    const float base_yaw = std::isfinite(rig_world_pose.yaw_rad)
                               ? rig_world_pose.yaw_rad
                               : 0.0F;
    const float obs_yaw =
        (state.view_mode == CameraViewMode::third_person &&
         std::isfinite(state.observer.yaw_offset_rad))
            ? state.observer.yaw_offset_rad
            : 0.0F;
    const float yaw = base_yaw + obs_yaw;
    const float fwd_x = std::sin(yaw);
    const float fwd_y = std::cos(yaw);
    const float rgt_x = std::cos(yaw);
    const float rgt_y = -std::sin(yaw);

    const float world_dx = (fwd_x * move_f + rgt_x * move_r) * dist;
    const float world_dy = (fwd_y * move_f + rgt_y * move_r) * dist;
    // Transform world horizontal step into anchor's local offset space so WASD
    // always moves intuitively on screen regardless of which way the actor faces.
    const float ayaw = std::isfinite(rig_world_pose.anchor_yaw_rad)
                           ? rig_world_pose.anchor_yaw_rad
                           : 0.0F;
    const float ca = std::cos(-ayaw);
    const float sa = std::sin(-ayaw);
    const float local_dx = world_dx * ca - world_dy * sa;
    const float local_dy = world_dx * sa + world_dy * ca;
    const float local_dz = move_u * dist;

    active_rig.offset.x = std::clamp(active_rig.offset.x + local_dx,
                                     -kMaxProfileOffsetUnits,
                                     kMaxProfileOffsetUnits);
    active_rig.offset.y = std::clamp(active_rig.offset.y + local_dy,
                                     -kMaxProfileOffsetUnits,
                                     kMaxProfileOffsetUnits);
    active_rig.offset.z =
        std::clamp(active_rig.offset.z + local_dz, 24.0F, kMaxProfileOffsetUnits);
  }

  // Mouse drag / arrow look adjustment (3P observer orbit still works while locked)
  const float dx = std::isfinite(input.look_dx_px) ? input.look_dx_px : 0.0F;
  const float dy = std::isfinite(input.look_dy_px) ? input.look_dy_px : 0.0F;
  if (std::abs(dx) > 1e-4F || std::abs(dy) > 1e-4F) {
    if (state.view_mode == CameraViewMode::first_person || input.ctrl_held) {
      if (!is_locked) {
        constexpr float kDegPerPx = 0.14F;
        active_rig.rotation_degrees.z = std::clamp(
            active_rig.rotation_degrees.z + dx * kDegPerPx,
            -kMaxProfileRotationDegrees, kMaxProfileRotationDegrees);
        active_rig.rotation_degrees.x = std::clamp(
            active_rig.rotation_degrees.x + dy * kDegPerPx, -75.0F, 75.0F);
      }
    } else {
      constexpr float kRadPerPx = 0.005F;
      state.observer.yaw_offset_rad += dx * kRadPerPx;
      state.observer.pitch_rad =
          std::clamp(state.observer.pitch_rad + dy * kRadPerPx, -0.35F, 1.25F);
    }
  }

  // Wheel actions:
  // - Shift+Ctrl+F + Wheel (or latched FOCUS mode in 1P): Focus Pull
  // - Shift+Ctrl+V + Wheel (or latched STOPS mode in 1P): Stop Pull
  // - Shift+Ctrl+Z + Wheel (or latched ZOOM mode in 1P): Optical Zoom (8-200mm)
  // - Plain Scroll in 3P: Observer Orbit Zoom (still allowed while locked)
  const float wheel =
      std::isfinite(input.wheel_steps) ? input.wheel_steps : 0.0F;
  if (std::abs(wheel) > 1e-4F) {
    auto apply_focus_wheel = [&](float steps) noexcept {
      if (is_locked) {
        return;
      }
      state.lens.enabled = true;
      state.lens.auto_focus = false;
      state.lens.focus_distance = std::clamp(
          state.lens.focus_distance * std::pow(1.12F, steps), 35.0F, 4000.0F);
    };
    auto apply_stops_wheel = [&](float steps) noexcept {
      if (is_locked) {
        return;
      }
      state.lens.enabled = true;
      state.lens.f_stop = step_f_stop(state.lens.f_stop, steps);
    };
    auto apply_zoom_wheel = [&](float steps) noexcept {
      if (is_locked) {
        return;
      }
      const float cur_mm = fov_deg_to_focal_length_mm(active_rig.fov_degrees);
      const float next_mm = step_focal_length_mm(cur_mm, steps);
      active_rig.fov_degrees = focal_length_mm_to_fov_deg(next_mm);
    };

    if (input.focus_chord_held) {
      state.wheel_mode = OperatorWheelMode::focus;
      apply_focus_wheel(wheel);
    } else if (input.stops_chord_held) {
      state.wheel_mode = OperatorWheelMode::stops;
      apply_stops_wheel(wheel);
    } else if (input.zoom_chord_held) {
      state.wheel_mode = OperatorWheelMode::zoom;
      apply_zoom_wheel(wheel);
    } else if (state.view_mode == CameraViewMode::third_person) {
      state.observer.distance = std::clamp(
          state.observer.distance * std::pow(0.88F, wheel), 70.0F, 900.0F);
    } else {
      switch (state.wheel_mode) {
      case OperatorWheelMode::stops:
        apply_stops_wheel(wheel);
        break;
      case OperatorWheelMode::zoom:
        apply_zoom_wheel(wheel);
        break;
      case OperatorWheelMode::focus:
      default:
        apply_focus_wheel(wheel);
        break;
      }
    }
  }

  // Dedicated hotkeys for Focus Pull (`[` / `]`) & Stop Pull (`-` / `=`)
  if (!is_locked) {
    if (input.focus_near_pressed) {
      state.lens.enabled = true;
      state.lens.auto_focus = false;
      state.lens.focus_distance =
          std::clamp(state.lens.focus_distance / 1.12F, 35.0F, 4000.0F);
    }
    if (input.focus_far_pressed) {
      state.lens.enabled = true;
      state.lens.auto_focus = false;
      state.lens.focus_distance =
          std::clamp(state.lens.focus_distance * 1.12F, 35.0F, 4000.0F);
    }
    if (input.stop_down_pressed) {
      state.lens.enabled = true;
      state.lens.f_stop = step_f_stop(state.lens.f_stop, -1.0F);
    }
    if (input.stop_up_pressed) {
      state.lens.enabled = true;
      state.lens.f_stop = step_f_stop(state.lens.f_stop, 1.0F);
    }
  }
}

LensImageSpaceParams
compute_lens_imagespace_params(const LensSettings &lens,
                               float subject_distance,
                               float focal_length_mm) noexcept {
  LensImageSpaceParams out;
  out.active = lens.enabled;
  const float safe_stop =
      std::isfinite(lens.f_stop) ? std::clamp(lens.f_stop, 1.4F, 16.0F) : 4.0F;
  const float safe_subj = std::isfinite(subject_distance)
                              ? std::clamp(subject_distance, 35.0F, 4000.0F)
                              : 220.0F;
  const float safe_focus =
      std::isfinite(lens.focus_distance)
          ? std::clamp(lens.focus_distance, 35.0F, 4000.0F)
          : 220.0F;
  const float safe_scale = std::isfinite(lens.dof_strength_scale)
                               ? std::clamp(lens.dof_strength_scale, 0.0F, 2.0F)
                               : 1.0F;
  const float f_mm =
      std::isfinite(focal_length_mm)
          ? std::clamp(focal_length_mm, kMinFocalLengthMm, kMaxFocalLengthMm)
          : 35.0F;

  // f/4.0 is neutral (1.0x brightness); wider apertures brighten, narrow darken.
  const float ev_delta = 2.0F * std::log2(4.0F / safe_stop);
  out.brightness_mult =
      std::clamp(std::pow(2.0F, ev_delta * 0.28F), 0.45F, 2.15F);

  out.dof_distance = lens.auto_focus ? safe_subj : safe_focus;

  // 35mm full-frame thin-lens DoF: CoC = 0.030mm, Skyrim ~70 game units / meter.
  constexpr float kCocMm = 0.030F;
  constexpr float kUnitsPerMeter = 70.0F;
  const float h_m = ((f_mm * f_mm) / (safe_stop * kCocMm) + f_mm) * 0.001F;
  const float s_m = std::max(0.25F, out.dof_distance / kUnitsPerMeter);
  const float f_m = f_mm * 0.001F;
  const float d_near_m = (h_m * s_m) / (h_m + std::max(0.0F, s_m - f_m));

  float deep_focus_atten = 1.0F;
  if (s_m >= h_m) {
    out.dof_range = 6000.0F;
    deep_focus_atten = 0.35F;
  } else {
    const float d_far_m = (h_m * s_m) / std::max(0.05F, h_m - s_m);
    out.dof_range =
        std::clamp((d_far_m - d_near_m) * kUnitsPerMeter, 18.0F, 6000.0F);
  }

  // Entrance pupil diameter (focal_mm / f-stop) governs bokeh disk intensity.
  const float pupil_mm = f_mm / safe_stop;
  out.dof_strength = std::clamp(
      (pupil_mm / 22.0F) * 0.78F * safe_scale * deep_focus_atten, 0.0F, 0.95F);
  return out;
}

SolvedCameraPose
solve_third_person_observer_pose(const SolvedCameraPose &rig_pose,
                                 const ObserverOrbitState &obs) noexcept {
  SolvedCameraPose out;
  const float dist = std::isfinite(obs.distance)
                         ? std::clamp(obs.distance, 70.0F, 900.0F)
                         : 220.0F;
  const float yaw = (std::isfinite(rig_pose.yaw_rad) ? rig_pose.yaw_rad : 0.0F) +
                    (std::isfinite(obs.yaw_offset_rad) ? obs.yaw_offset_rad : 0.45F);
  const float pitch = std::isfinite(obs.pitch_rad)
                          ? std::clamp(obs.pitch_rad, -0.35F, 1.25F)
                          : 0.35F;

  const float cp = std::cos(pitch);
  const float sp = std::sin(pitch);
  // Step backward along (-sin(yaw), -cos(yaw)) and elevated along +Z
  const float back_x = -std::sin(yaw) * cp * dist;
  const float back_y = -std::cos(yaw) * cp * dist;
  const float up_z = sp * dist;

  out.position = Vector3{
      rig_pose.position.x + back_x,
      rig_pose.position.y + back_y,
      std::max(rig_pose.position.z - 16.0F, rig_pose.position.z + up_z),
  };
  out.look_target = rig_pose.position;

  const float dx = out.look_target.x - out.position.x;
  const float dy = out.look_target.y - out.position.y;
  const float dz = out.look_target.z - out.position.z;
  const float horiz = std::hypot(dx, dy);

  out.yaw_rad = (horiz > 1e-3F) ? std::atan2(dx, dy) : yaw;
  out.pitch_rad =
      std::clamp((horiz > 1e-3F || std::abs(dz) > 1e-3F)
                     ? std::atan2(-dz, std::max(horiz, 1e-3F))
                     : pitch,
                 -1.45F, 1.45F);
  out.fov_degrees = 70.0F;
  const float rad_to_deg = static_cast<float>(180.0 / kPi);
  out.rotation_degrees = Vector3{out.pitch_rad * rad_to_deg, 0.0F,
                                 out.yaw_rad * rad_to_deg};
  out.anchor_resolved = true;
  return out;
}

ProjectedScreenPoint
project_world_point(const WorldProjectionMatrix &proj, const Vector3 &world_pt,
                    float screen_w, float screen_h) noexcept {
  ProjectedScreenPoint out;
  if (!proj.valid || !(screen_w > 0.0F) || !(screen_h > 0.0F)) {
    return out;
  }
  const float w = proj.m[3][0] * world_pt.x + proj.m[3][1] * world_pt.y +
                  proj.m[3][2] * world_pt.z + proj.m[3][3];
  if (!std::isfinite(w) || w <= 1e-5F) {
    return out;
  }
  const float inv_w = 1.0F / w;
  const float ndc_x =
      (proj.m[0][0] * world_pt.x + proj.m[0][1] * world_pt.y +
       proj.m[0][2] * world_pt.z + proj.m[0][3]) *
      inv_w;
  const float ndc_y =
      (proj.m[1][0] * world_pt.x + proj.m[1][1] * world_pt.y +
       proj.m[1][2] * world_pt.z + proj.m[1][3]) *
      inv_w;
  const float ndc_z =
      (proj.m[2][0] * world_pt.x + proj.m[2][1] * world_pt.y +
       proj.m[2][2] * world_pt.z + proj.m[2][3]) *
      inv_w;

  if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y) || !std::isfinite(ndc_z) ||
      ndc_z < 0.0F || ndc_z > 1.0F) {
    return out;
  }

  const float span_x = std::max(1e-4F, proj.port_right - proj.port_left);
  const float span_y = std::max(1e-4F, proj.port_top - proj.port_bottom);
  const float norm_x = (0.5F + 0.5F * ndc_x) * span_x + proj.port_left;
  const float norm_y = (0.5F + 0.5F * ndc_y) * span_y + proj.port_bottom;

  out.x = norm_x * screen_w;
  out.y = (1.0F - norm_y) * screen_h;
  out.depth = ndc_z;
  out.visible = true;
  return out;
}

std::vector<PropLineSegment>
build_camera_prop_wireframe(const SolvedCameraPose &rig_pose,
                            float focus_distance) noexcept {
  std::vector<PropLineSegment> segs;
  segs.reserve(40U);

  auto add_box = [&](float x0, float x1, float y0, float y1, float z0, float z1,
                     int kind) {
    const Vector3 c000 = camera_local_to_world(rig_pose, x0, y0, z0);
    const Vector3 c100 = camera_local_to_world(rig_pose, x1, y0, z0);
    const Vector3 c110 = camera_local_to_world(rig_pose, x1, y1, z0);
    const Vector3 c010 = camera_local_to_world(rig_pose, x0, y1, z0);
    const Vector3 c001 = camera_local_to_world(rig_pose, x0, y0, z1);
    const Vector3 c101 = camera_local_to_world(rig_pose, x1, y0, z1);
    const Vector3 c111 = camera_local_to_world(rig_pose, x1, y1, z1);
    const Vector3 c011 = camera_local_to_world(rig_pose, x0, y1, z1);

    segs.push_back({c000, c100, kind});
    segs.push_back({c100, c110, kind});
    segs.push_back({c110, c010, kind});
    segs.push_back({c010, c000, kind});

    segs.push_back({c001, c101, kind});
    segs.push_back({c101, c111, kind});
    segs.push_back({c111, c011, kind});
    segs.push_back({c011, c001, kind});

    segs.push_back({c000, c001, kind});
    segs.push_back({c100, c101, kind});
    segs.push_back({c110, c111, kind});
    segs.push_back({c010, c011, kind});
  };

  // Cinema camera body + top handle
  add_box(-9.0F, 9.0F, -14.0F, 12.0F, -8.0F, 8.0F, 0);
  // Matte box lens hood protruding forward (+Y)
  add_box(-11.0F, 11.0F, 12.0F, 22.0F, -7.0F, 7.0F, 1);

  // Top carry handle
  const Vector3 h0 = camera_local_to_world(rig_pose, 0.0F, -6.0F, 8.0F);
  const Vector3 h1 = camera_local_to_world(rig_pose, 0.0F, -6.0F, 14.0F);
  const Vector3 h2 = camera_local_to_world(rig_pose, 0.0F, 8.0F, 14.0F);
  const Vector3 h3 = camera_local_to_world(rig_pose, 0.0F, 8.0F, 8.0F);
  segs.push_back({h0, h1, 0});
  segs.push_back({h1, h2, 0});
  segs.push_back({h2, h3, 0});

  // Tripod / gimbal pedestal extending toward ground
  const Vector3 hub = camera_local_to_world(rig_pose, 0.0F, 0.0F, -10.0F);
  const Vector3 leg_a{rig_pose.position.x, rig_pose.position.y - 26.0F,
                      rig_pose.position.z - 68.0F};
  const Vector3 leg_b{rig_pose.position.x + 22.0F, rig_pose.position.y + 18.0F,
                      rig_pose.position.z - 68.0F};
  const Vector3 leg_c{rig_pose.position.x - 22.0F, rig_pose.position.y + 18.0F,
                      rig_pose.position.z - 68.0F};
  segs.push_back({hub, leg_a, 2});
  segs.push_back({hub, leg_b, 2});
  segs.push_back({hub, leg_c, 2});

  // FOV frustum pyramid
  const float half_fov_rad =
      std::clamp(rig_pose.fov_degrees, kMinLensFovDegrees, kMaxLensFovDegrees) *
      0.5F * static_cast<float>(kPi / 180.0);
  const float frust_len = 85.0F;
  const float half_w = std::tan(half_fov_rad) * frust_len;
  const float half_h = half_w * (9.0F / 16.0F);
  const Vector3 apex = camera_local_to_world(rig_pose, 0.0F, 22.0F, 0.0F);
  const Vector3 f_tl =
      camera_local_to_world(rig_pose, -half_w, 22.0F + frust_len, half_h);
  const Vector3 f_tr =
      camera_local_to_world(rig_pose, half_w, 22.0F + frust_len, half_h);
  const Vector3 f_br =
      camera_local_to_world(rig_pose, half_w, 22.0F + frust_len, -half_h);
  const Vector3 f_bl =
      camera_local_to_world(rig_pose, -half_w, 22.0F + frust_len, -half_h);
  segs.push_back({apex, f_tl, 3});
  segs.push_back({apex, f_tr, 3});
  segs.push_back({apex, f_br, 3});
  segs.push_back({apex, f_bl, 3});
  segs.push_back({f_tl, f_tr, 3});
  segs.push_back({f_tr, f_br, 3});
  segs.push_back({f_br, f_bl, 3});
  segs.push_back({f_bl, f_tl, 3});

  // Live focus-plane indicator rectangle
  const float clamped_focus = std::clamp(focus_distance, 35.0F, 450.0F);
  const float fp_w = std::tan(half_fov_rad) * clamped_focus * 0.45F;
  const float fp_h = fp_w * (9.0F / 16.0F);
  const Vector3 p_tl =
      camera_local_to_world(rig_pose, -fp_w, clamped_focus, fp_h);
  const Vector3 p_tr =
      camera_local_to_world(rig_pose, fp_w, clamped_focus, fp_h);
  const Vector3 p_br =
      camera_local_to_world(rig_pose, fp_w, clamped_focus, -fp_h);
  const Vector3 p_bl =
      camera_local_to_world(rig_pose, -fp_w, clamped_focus, -fp_h);
  segs.push_back({p_tl, p_tr, 4});
  segs.push_back({p_tr, p_br, 4});
  segs.push_back({p_br, p_bl, 4});
  segs.push_back({p_bl, p_tl, 4});

  return segs;
}

} // namespace skyrim_cinema
