#include "skyrim_cinema/camera_rig_solver.h"

#include <algorithm>
#include <cmath>

namespace skyrim_cinema {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] Quaternion multiply_quats(const Quaternion &a,
                                        const Quaternion &b) noexcept {
  return Quaternion{
      a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
      a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
      a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
      a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
  };
}

[[nodiscard]] Quaternion normalize_quat(const Quaternion &q) noexcept {
  const float n2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
  if (!(n2 > 1e-12F)) {
    return Quaternion{1.0F, 0.0F, 0.0F, 0.0F};
  }
  const float inv = 1.0F / std::sqrt(n2);
  return Quaternion{q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

[[nodiscard]] Quaternion extract_horizontal_yaw_quaternion(const Quaternion &q,
                                                         float *out_yaw_rad = nullptr) noexcept {
  const Quaternion u = normalize_quat(q);
  // Extract pure Z-axis heading so pitch/roll never tilt rig arms underground.
  const float siny_cosp = 2.0F * (u.w * u.z + u.x * u.y);
  const float cosy_cosp = 1.0F - 2.0F * (u.y * u.y + u.z * u.z);
  const float yaw = std::atan2(siny_cosp, cosy_cosp);
  if (out_yaw_rad != nullptr) {
    *out_yaw_rad = yaw;
  }
  const float hz = yaw * 0.5F;
  return Quaternion{std::cos(hz), 0.0F, 0.0F, std::sin(hz)};
}

} // namespace

bool NormalizedCropRect::is_identity() const noexcept {
  return u0 <= 0.001F && v0 <= 0.001F && u1 >= 0.999F && v1 >= 0.999F;
}

Quaternion euler_xyz_to_quaternion(float pitch_x_rad, float roll_y_rad,
                                   float yaw_z_rad) noexcept {
  const float hx = pitch_x_rad * 0.5F;
  const float hy = roll_y_rad * 0.5F;
  const float hz = yaw_z_rad * 0.5F;

  const Quaternion qx{std::cos(hx), std::sin(hx), 0.0F, 0.0F};
  const Quaternion qy{std::cos(hy), 0.0F, std::sin(hy), 0.0F};
  const Quaternion qz{std::cos(hz), 0.0F, 0.0F, std::sin(hz)};
  return normalize_quat(multiply_quats(qx, multiply_quats(qy, qz)));
}

Quaternion skyrim_euler_to_quaternion(float pitch_x_rad, float roll_y_rad,
                                      float cw_yaw_z_rad) noexcept {
  // Skyrim GetAngleZ is clockwise from +Y (+pi/2 = +X); negate for RH +Z.
  return euler_xyz_to_quaternion(pitch_x_rad, roll_y_rad, -cw_yaw_z_rad);
}

Vector3 rotate_vector_by_quaternion(const Quaternion &q,
                                    const Vector3 &v) noexcept {
  const Quaternion u = normalize_quat(q);
  const Quaternion p{0.0F, v.x, v.y, v.z};
  const Quaternion u_conj{u.w, -u.x, -u.y, -u.z};
  const Quaternion r = multiply_quats(multiply_quats(u, p), u_conj);
  return Vector3{r.x, r.y, r.z};
}

SolvedCameraPose solve_camera_rig_pose(const CameraRig &rig,
                                       const SceneFrame *frame,
                                       const Vector3 &scene_origin,
                                       double elapsed_seconds) noexcept {
  SolvedCameraPose out;
  out.fov_degrees = std::clamp(rig.fov_degrees, 10.0F, 135.0F);

  Vector3 base_pos = scene_origin;
  Quaternion base_rot{1.0F, 0.0F, 0.0F, 0.0F};
  bool use_anchor_rotation = false;
  bool actor_anchor = false;

  float anchor_yaw = 0.0F;
  if (frame != nullptr && frame->actor_count > 0) {
    if (rig.anchor == "player" || rig.anchor == "actor_a" ||
        rig.anchor == "player_pov") {
      base_pos = frame->actors[0].position;
      base_rot =
          extract_horizontal_yaw_quaternion(frame->actors[0].orientation, &anchor_yaw);
      use_anchor_rotation = true;
      actor_anchor = true;
      out.anchor_resolved = true;
    } else if (rig.anchor == "actor_b" || rig.anchor == "actor_b_pov") {
      const std::size_t idx = (frame->actor_count > 1U) ? 1U : 0U;
      base_pos = frame->actors[idx].position;
      base_rot =
          extract_horizontal_yaw_quaternion(frame->actors[idx].orientation, &anchor_yaw);
      use_anchor_rotation = true;
      actor_anchor = true;
      out.anchor_resolved = true;
    } else if (rig.anchor == "midpoint") {
      if (frame->actor_count > 1U) {
        const Vector3 &p0 = frame->actors[0].position;
        const Vector3 &p1 = frame->actors[1].position;
        base_pos = Vector3{
            0.5F * (p0.x + p1.x),
            0.5F * (p0.y + p1.y),
            0.5F * (p0.z + p1.z),
        };
        const float sep_dx = p1.x - p0.x;
        const float sep_dy = p1.y - p0.y;
        const float sep_len = std::hypot(sep_dx, sep_dy);
        if (sep_len > 10.0F) {
          // Align rig +X along the speaker-to-speaker line so -Y frames both side-on.
          const float line_yaw = std::atan2(sep_dy, sep_dx);
          anchor_yaw = line_yaw;
          const float hz = line_yaw * 0.5F;
          base_rot = Quaternion{std::cos(hz), 0.0F, 0.0F, std::sin(hz)};
        } else {
          base_rot = extract_horizontal_yaw_quaternion(
              frame->actors[0].orientation, &anchor_yaw);
        }
      } else {
        base_pos = frame->actors[0].position;
        base_rot = extract_horizontal_yaw_quaternion(
            frame->actors[0].orientation, &anchor_yaw);
      }
      use_anchor_rotation = true;
      actor_anchor = true;
      out.anchor_resolved = true;
    } else {
      // scene_origin
      out.anchor_resolved = true;
    }
  } else {
    out.anchor_resolved = (rig.anchor == "scene_origin");
  }
  out.anchor_yaw_rad = anchor_yaw;

  Vector3 offset = rig.offset;
  if (offset.x == 0.0F && offset.y == 0.0F && offset.z == 0.0F) {
    // Provide clean sensible default offset if rig had zero vector
    if (rig.anchor == "player_pov") {
      offset = Vector3{0.0F, 0.0F, 118.0F};
    } else if (rig.anchor == "actor_b_pov") {
      offset = Vector3{0.0F, 18.0F, 118.0F};
    } else if (rig.anchor == "actor_a" || rig.anchor == "actor_b") {
      offset = Vector3{0.0F, 145.0F, 128.0F};
    } else {
      offset = Vector3{0.0F, -280.0F, 155.0F};
    }
  }

  Vector3 rotated_offset =
      use_anchor_rotation ? rotate_vector_by_quaternion(base_rot, offset)
                          : offset;

  if (rig.motion == "dolly") {
    const float lateral = static_cast<float>(std::sin(elapsed_seconds * 0.45)) * 45.0F;
    rotated_offset.x += lateral;
  } else if (rig.motion == "orbit") {
    const float radius = std::max(
        60.0F, std::hypot(rotated_offset.x, rotated_offset.y));
    const float base_ang = std::atan2(rotated_offset.y, rotated_offset.x);
    const float theta = base_ang + static_cast<float>(elapsed_seconds * 0.35);
    rotated_offset.x = radius * std::cos(theta);
    rotated_offset.y = radius * std::sin(theta);
  }

  out.position = Vector3{
      base_pos.x + rotated_offset.x,
      base_pos.y + rotated_offset.y,
      std::max(base_pos.z + 24.0F, base_pos.z + rotated_offset.z),
  };

  const float deg_to_rad = static_cast<float>(kPi / 180.0);
  if (rig.motion == "panorama_360" || rig.motion == "whip_pan") {
    out.direct_orientation = true;
    const float base_skyrim_yaw = -anchor_yaw;
    float sweep_rad = 0.0F;
    if (rig.motion == "panorama_360") {
      sweep_rad = static_cast<float>(elapsed_seconds * (2.0 * kPi / 20.0));
    } else if (std::abs(rig.rotation_degrees.z) < 0.05F) {
      // Default brisk whip-pan beat when keyframe rotation_delta is zero
      const float phase = static_cast<float>(std::fmod(std::max(0.0, elapsed_seconds), 4.0));
      if (phase < 0.40F) {
        const float u = phase / 0.40F;
        sweep_rad = (120.0F * deg_to_rad) * (u * u * (3.0F - 2.0F * u));
      } else {
        sweep_rad = 120.0F * deg_to_rad;
      }
    }
    out.yaw_rad = base_skyrim_yaw + sweep_rad + (rig.rotation_degrees.z * deg_to_rad);
    out.pitch_rad = std::clamp(rig.rotation_degrees.x * deg_to_rad, -1.45F, 1.45F);
    out.roll_rad = std::clamp(rig.rotation_degrees.y, -45.0F, 45.0F) * deg_to_rad;
    const float cp = std::cos(out.pitch_rad);
    const float sp = std::sin(out.pitch_rad);
    const float cy = std::cos(out.yaw_rad);
    const float sy = std::sin(out.yaw_rad);
    out.look_target = Vector3{
        out.position.x + sy * cp * 200.0F,
        out.position.y + cy * cp * 200.0F,
        out.position.z - sp * 200.0F,
    };
    out.rotation_degrees = Vector3{
        out.pitch_rad / deg_to_rad,
        std::clamp(rig.rotation_degrees.y, -45.0F, 45.0F),
        out.yaw_rad / deg_to_rad,
    };
    return out;
  }

  // Eye-level aim target when framing actors (~112 Skyrim units above feet)
  Vector3 target_pos = base_pos;
  if (rig.anchor == "actor_b_pov") {
    if (frame != nullptr && frame->actor_count > 1U) {
      target_pos = frame->actors[0].position;
    } else {
      const Vector3 ahead = rotate_vector_by_quaternion(base_rot, Vector3{0.0F, 220.0F, 0.0F});
      target_pos = Vector3{base_pos.x + ahead.x, base_pos.y + ahead.y, base_pos.z};
    }
  } else if (rig.anchor == "player_pov") {
    const Vector3 ahead = rotate_vector_by_quaternion(base_rot, Vector3{0.0F, 220.0F, 0.0F});
    target_pos = Vector3{base_pos.x + ahead.x, base_pos.y + ahead.y, base_pos.z};
  } else if (rig.id.find("shoulder") != std::string::npos && frame != nullptr &&
             frame->actor_count > 1U) {
    target_pos = frame->actors[1].position;
  }
  out.look_target = Vector3{
      target_pos.x,
      target_pos.y,
      target_pos.z + (actor_anchor ? 112.0F : 90.0F),
  };

  const float dx = out.look_target.x - out.position.x;
  const float dy = out.look_target.y - out.position.y;
  const float dz = out.look_target.z - out.position.z;
  const float horiz = std::hypot(dx, dy);

  float yaw = (horiz > 1e-3F) ? std::atan2(dx, dy) : 0.0F;
  float pitch = (horiz > 1e-3F || std::abs(dz) > 1e-3F)
                    ? std::atan2(-dz, std::max(horiz, 1e-3F))
                    : 0.0F;

  pitch += rig.rotation_degrees.x * deg_to_rad;
  yaw += rig.rotation_degrees.z * deg_to_rad;

  out.pitch_rad = std::clamp(pitch, -1.45F, 1.45F);
  out.yaw_rad = yaw;
  out.roll_rad = std::clamp(rig.rotation_degrees.y, -45.0F, 45.0F) * deg_to_rad;
  out.rotation_degrees = Vector3{
      out.pitch_rad / deg_to_rad,
      std::clamp(rig.rotation_degrees.y, -45.0F, 45.0F),
      out.yaw_rad / deg_to_rad,
  };
  return out;
}

NormalizedCropRect
compute_virtual_camera_crop(const CameraRig &active_rig,
                            const CameraRig &primary_rig) noexcept {
  if (active_rig.id == primary_rig.id) {
    return NormalizedCropRect{0.0F, 0.0F, 1.0F, 1.0F};
  }

  const double active_fov =
      std::clamp(static_cast<double>(active_rig.fov_degrees), 20.0, 120.0);
  const double primary_fov =
      std::clamp(static_cast<double>(primary_rig.fov_degrees), 20.0, 120.0);
  const double ratio =
      std::tan(active_fov * kPi / 360.0) / std::tan(primary_fov * kPi / 360.0);

  // Clamp scale <= 0.90 so every distinct rig yields a visible re-frame even if FOV matches.
  const float scale = std::clamp(static_cast<float>(ratio), 0.42F, 0.90F);

  float cx = 0.5F;
  float cy = 0.47F;

  if (active_rig.anchor == "actor_a" || active_rig.anchor == "player") {
    cx = 0.36F;
    cy = 0.44F;
  } else if (active_rig.anchor == "actor_b") {
    cx = 0.64F;
    cy = 0.44F;
  } else if (active_rig.anchor == "midpoint") {
    cx = 0.50F;
    cy = 0.48F;
  }

  if (active_rig.id.find("shoulder") != std::string::npos) {
    cx = std::clamp(cx + 0.08F, 0.25F, 0.78F);
    cy = 0.43F;
  }

  cx = std::clamp(cx + std::clamp(active_rig.offset.x / 800.0F, -0.14F, 0.14F),
                  0.15F, 0.85F);
  cy = std::clamp(cy - std::clamp(active_rig.offset.z / 800.0F, -0.12F, 0.12F),
                  0.15F, 0.85F);

  const float u0 = std::clamp(cx - 0.5F * scale, 0.0F, 1.0F - scale);
  const float v0 = std::clamp(cy - 0.5F * scale, 0.0F, 1.0F - scale);
  return NormalizedCropRect{
      u0,
      v0,
      std::clamp(u0 + scale, u0 + 0.05F, 1.0F),
      std::clamp(v0 + scale, v0 + 0.05F, 1.0F),
  };
}

} // namespace skyrim_cinema
