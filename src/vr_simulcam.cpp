#include "skyrim_cinema/vr_simulcam.h"

#include "skyrim_cinema/camera_rig_solver.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cmath>

namespace skyrim_cinema {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] float dot_quat(const Quaternion &a, const Quaternion &b) noexcept {
  return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] Quaternion norm_quat(const Quaternion &q) noexcept {
  const float n2 = dot_quat(q, q);
  if (!(n2 > 1e-12F)) {
    return Quaternion{1.0F, 0.0F, 0.0F, 0.0F};
  }
  const float inv = 1.0F / std::sqrt(n2);
  return Quaternion{q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

[[nodiscard]] Quaternion slerp_quat(const Quaternion &a_in,
                                    const Quaternion &b_in, float t) noexcept {
  const Quaternion a = norm_quat(a_in);
  Quaternion b = norm_quat(b_in);
  float cos_half = dot_quat(a, b);
  if (cos_half < 0.0F) {
    b = Quaternion{-b.w, -b.x, -b.y, -b.z};
    cos_half = -cos_half;
  }
  cos_half = std::clamp(cos_half, -1.0F, 1.0F);
  if (cos_half > 0.9995F) {
    return norm_quat(Quaternion{
        a.w + (b.w - a.w) * t,
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
    });
  }
  const float half_theta = std::acos(cos_half);
  const float sin_half = std::sqrt(std::max(0.0F, 1.0F - cos_half * cos_half));
  if (sin_half < 1e-5F) {
    return a;
  }
  const float wa = std::sin((1.0F - t) * half_theta) / sin_half;
  const float wb = std::sin(t * half_theta) / sin_half;
  return norm_quat(Quaternion{
      wa * a.w + wb * b.w,
      wa * a.x + wb * b.x,
      wa * a.y + wb * b.y,
      wa * a.z + wb * b.z,
  });
}

void quat_to_euler_xyz_rad(const Quaternion &q_in, float &out_pitch_x,
                           float &out_roll_y, float &out_yaw_z) noexcept {
  const Quaternion q = norm_quat(q_in);
  const float r02 = 2.0F * (q.x * q.z + q.w * q.y);
  const float clamped = std::clamp(r02, -1.0F, 1.0F);
  out_roll_y = std::asin(clamped);

  if (std::abs(clamped) < 0.99999F) {
    const float r12 = 2.0F * (q.y * q.z - q.w * q.x);
    const float r22 = 1.0F - 2.0F * (q.x * q.x + q.y * q.y);
    out_pitch_x = std::atan2(-r12, r22);

    const float r01 = 2.0F * (q.x * q.y - q.w * q.z);
    const float r00 = 1.0F - 2.0F * (q.y * q.y + q.z * q.z);
    out_yaw_z = std::atan2(-r01, r00);
  } else {
    const float r21 = 2.0F * (q.y * q.z + q.w * q.x);
    const float r11 = 1.0F - 2.0F * (q.x * q.x + q.z * q.z);
    out_pitch_x = std::atan2(r21, r11);
    out_yaw_z = 0.0F;
  }
}

[[nodiscard]] float exp_alpha(double dt_sec, float hz) noexcept {
  if (dt_sec <= 0.0 || hz <= 0.0F) {
    return 1.0F;
  }
  return std::clamp(
      static_cast<float>(1.0 - std::exp(-dt_sec * static_cast<double>(hz))),
      0.0F, 1.0F);
}

[[nodiscard]] float dot_vec3(const Vector3 &a, const Vector3 &b) noexcept {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

} // namespace

void VrSimulCamEngine::reset() noexcept {
  has_filter_state_ = false;
  filtered_pos_ = Vector3{};
  filtered_rot_ = Quaternion{1.0F, 0.0F, 0.0F, 0.0F};
  for (auto &s : slots_) {
    s = VrTripodSlot{};
  }
  active_slot_ = 0;
  tripod_locked_ = false;
}

void VrSimulCamEngine::set_config(const VrSimulCamConfig &cfg) noexcept {
  config_.position_smoothing_hz =
      std::clamp(cfg.position_smoothing_hz, 0.5F, 90.0F);
  config_.rotation_smoothing_hz =
      std::clamp(cfg.rotation_smoothing_hz, 0.5F, 90.0F);
  config_.horizon_level_strength =
      std::clamp(cfg.horizon_level_strength, 0.0F, 1.0F);
  config_.intentional_roll_deg =
      std::clamp(cfg.intentional_roll_deg, -45.0F, 45.0F);
  config_.focal_length_mm =
      std::clamp(cfg.focal_length_mm, kMinFocalLengthMm, kMaxFocalLengthMm);
  config_.focus_distance = std::clamp(cfg.focus_distance, 15.0F, 4000.0F);
  config_.f_stop = std::clamp(cfg.f_stop, 1.4F, 16.0F);
  config_.wrist_slate_width_m = std::clamp(cfg.wrist_slate_width_m, 0.1F, 1.2F);
  config_.wrist_slate_height_m =
      std::clamp(cfg.wrist_slate_height_m, 0.08F, 0.8F);
  config_.max_frame_budget_ms = std::clamp(cfg.max_frame_budget_ms, 4.0F, 33.3F);
}

VrSimulCamOutput VrSimulCamEngine::step(const VrControllerPose &right_hand,
                                        const VrControllerPose &left_hand,
                                        double dt_sec,
                                        double last_frame_ms) noexcept {
  const double dt = std::clamp(dt_sec, 0.0, 0.25);

  if (left_hand.valid && dt > 0.0) {
    if (std::abs(left_hand.stick_y) > 0.20F) {
      const float sign = (left_hand.stick_y > 0.0F) ? 1.0F : -1.0F;
      const float mag = (std::abs(left_hand.stick_y) - 0.20F) / 0.80F;
      config_.focal_length_mm = std::clamp(
          config_.focal_length_mm + sign * mag * 55.0F * static_cast<float>(dt),
          kMinFocalLengthMm, kMaxFocalLengthMm);
    }
    if (left_hand.grip > 0.50F && std::abs(left_hand.stick_x) > 0.20F) {
      const float sign = (left_hand.stick_x > 0.0F) ? 1.0F : -1.0F;
      const float mag = (std::abs(left_hand.stick_x) - 0.20F) / 0.80F;
      const float rate = std::max(45.0F, config_.focus_distance * 0.65F);
      config_.focus_distance = std::clamp(
          config_.focus_distance + sign * mag * rate * static_cast<float>(dt),
          15.0F, 4000.0F);
    }
  }

  if (right_hand.valid) {
    if (!has_filter_state_) {
      filtered_pos_ = right_hand.position;
      filtered_rot_ = norm_quat(right_hand.orientation);
      has_filter_state_ = true;
    } else {
      const float a_pos = exp_alpha(dt, config_.position_smoothing_hz);
      const float a_rot = exp_alpha(dt, config_.rotation_smoothing_hz);
      filtered_pos_ = Vector3{
          filtered_pos_.x + (right_hand.position.x - filtered_pos_.x) * a_pos,
          filtered_pos_.y + (right_hand.position.y - filtered_pos_.y) * a_pos,
          filtered_pos_.z + (right_hand.position.z - filtered_pos_.z) * a_pos,
      };
      filtered_rot_ = slerp_quat(filtered_rot_, right_hand.orientation, a_rot);
    }
  }

  VrSimulCamOutput out{};
  out.active_slot = active_slot_;
  out.comfort_budget_ok =
      (last_frame_ms <= static_cast<double>(config_.max_frame_budget_ms));

  const float rad_to_deg = static_cast<float>(180.0 / kPi);
  const float deg_to_rad = static_cast<float>(kPi / 180.0);

  if (tripod_locked_) {
    const auto &locked_slot = slots_[static_cast<std::size_t>(active_slot_)];
    if (locked_slot.occupied) {
      out.position = locked_slot.world_position;
      out.orientation = locked_slot.world_orientation;
      out.focal_length_mm = locked_slot.focal_length_mm;
      out.focus_distance = locked_slot.focus_distance;
      out.f_stop = locked_slot.f_stop;
      out.tripod_locked = true;
      float px = 0.0F;
      float ry = 0.0F;
      float yz = 0.0F;
      quat_to_euler_xyz_rad(out.orientation, px, ry, yz);
      out.pitch_deg = px * rad_to_deg;
      out.roll_deg = ry * rad_to_deg;
      out.yaw_deg = yz * rad_to_deg;
      out.fov_degrees = focal_length_mm_to_fov_deg(out.focal_length_mm);
      return out;
    }
  }

  float px = 0.0F;
  float ry = 0.0F;
  float yz = 0.0F;
  quat_to_euler_xyz_rad(filtered_rot_, px, ry, yz);
  const float target_roll_rad = config_.intentional_roll_deg * deg_to_rad;
  const float leveled_roll_rad =
      ry + (target_roll_rad - ry) * config_.horizon_level_strength;

  out.position = filtered_pos_;
  out.orientation = euler_xyz_to_quaternion(px, leveled_roll_rad, yz);
  out.pitch_deg = px * rad_to_deg;
  out.roll_deg = leveled_roll_rad * rad_to_deg;
  out.yaw_deg = yz * rad_to_deg;
  out.focal_length_mm = config_.focal_length_mm;
  out.focus_distance = config_.focus_distance;
  out.f_stop = config_.f_stop;
  out.fov_degrees = focal_length_mm_to_fov_deg(out.focal_length_mm);
  out.tripod_locked = false;
  return out;
}

bool VrSimulCamEngine::drop_tripod(int slot_index, std::string_view label) {
  if (slot_index < 0 || slot_index >= static_cast<int>(kTripodSlotCount)) {
    return false;
  }
  const auto snap = step(VrControllerPose{}, VrControllerPose{}, 0.0, 8.0);
  auto &dst = slots_[static_cast<std::size_t>(slot_index)];
  dst.occupied = true;
  dst.world_position = snap.position;
  dst.world_orientation = snap.orientation;
  dst.focal_length_mm = config_.focal_length_mm;
  dst.focus_distance = config_.focus_distance;
  dst.f_stop = config_.f_stop;
  dst.label = label.empty() ? ("VR Tripod " + std::to_string(slot_index + 1))
                            : std::string{label};
  active_slot_ = slot_index;
  tripod_locked_ = true;
  return true;
}

bool VrSimulCamEngine::select_tripod_slot(int slot_index) noexcept {
  if (slot_index < 0 || slot_index >= static_cast<int>(kTripodSlotCount)) {
    return false;
  }
  active_slot_ = slot_index;
  tripod_locked_ = slots_[static_cast<std::size_t>(slot_index)].occupied;
  return true;
}

void VrSimulCamEngine::release_tripod_lock() noexcept { tripod_locked_ = false; }

const VrTripodSlot &VrSimulCamEngine::slot(int slot_index) const noexcept {
  const int clamped =
      std::clamp(slot_index, 0, static_cast<int>(kTripodSlotCount) - 1);
  return slots_[static_cast<std::size_t>(clamped)];
}

CameraRig VrSimulCamEngine::export_slot_as_camera_rig(
    int slot_index, const Vector3 &anchor_origin) const {
  const int clamped =
      std::clamp(slot_index, 0, static_cast<int>(kTripodSlotCount) - 1);
  const auto &s = slots_[static_cast<std::size_t>(clamped)];
  CameraRig rig{};
  rig.id = "camera-" + std::to_string(clamped + 1);
  rig.role = s.label.empty() ? ("VR Tripod " + std::to_string(clamped + 1))
                             : s.label;
  rig.anchor = "scene_origin";
  rig.motion = "fixed";
  rig.offset = Vector3{
      s.world_position.x - anchor_origin.x,
      s.world_position.y - anchor_origin.y,
      s.world_position.z - anchor_origin.z,
  };
  float px = 0.0F;
  float ry = 0.0F;
  float yz = 0.0F;
  quat_to_euler_xyz_rad(s.world_orientation, px, ry, yz);
  const float rad_to_deg = static_cast<float>(180.0 / kPi);
  rig.rotation_degrees = Vector3{
      px * rad_to_deg,
      std::clamp(ry * rad_to_deg, -45.0F, 45.0F),
      yz * rad_to_deg,
  };
  rig.fov_degrees = focal_length_mm_to_fov_deg(s.focal_length_mm);
  return rig;
}

bool VrSimulCamEngine::raycast_wrist_slate(
    const Vector3 &ray_origin, const Vector3 &ray_dir,
    const Vector3 &slate_center, const Quaternion &slate_rot, float width_m,
    float height_m, float &out_u, float &out_v) noexcept {
  if (width_m <= 1e-4F || height_m <= 1e-4F) {
    return false;
  }
  const float dir_len =
      std::sqrt(ray_dir.x * ray_dir.x + ray_dir.y * ray_dir.y +
                ray_dir.z * ray_dir.z);
  if (!(dir_len > 1e-6F)) {
    return false;
  }
  const Vector3 d{ray_dir.x / dir_len, ray_dir.y / dir_len,
                  ray_dir.z / dir_len};
  const Vector3 right =
      rotate_vector_by_quaternion(slate_rot, Vector3{1.0F, 0.0F, 0.0F});
  const Vector3 up =
      rotate_vector_by_quaternion(slate_rot, Vector3{0.0F, 1.0F, 0.0F});
  const Vector3 normal =
      rotate_vector_by_quaternion(slate_rot, Vector3{0.0F, 0.0F, 1.0F});

  const float denom = dot_vec3(d, normal);
  if (std::abs(denom) < 1e-5F) {
    return false;
  }
  const Vector3 to_center{
      slate_center.x - ray_origin.x,
      slate_center.y - ray_origin.y,
      slate_center.z - ray_origin.z,
  };
  const float t = dot_vec3(to_center, normal) / denom;
  if (t < 0.0F) {
    return false;
  }
  const Vector3 hit{
      ray_origin.x + d.x * t,
      ray_origin.y + d.y * t,
      ray_origin.z + d.z * t,
  };
  const Vector3 rel{
      hit.x - slate_center.x,
      hit.y - slate_center.y,
      hit.z - slate_center.z,
  };
  const float u = dot_vec3(rel, right) / width_m + 0.5F;
  const float v = 0.5F - dot_vec3(rel, up) / height_m;
  if (u < 0.0F || u > 1.0F || v < 0.0F || v > 1.0F) {
    return false;
  }
  out_u = u;
  out_v = v;
  return true;
}

bool VrSimulCamEngine::is_openvr_module_loaded() noexcept {
  return GetModuleHandleW(L"openvr_api.dll") != nullptr;
}

} // namespace skyrim_cinema
