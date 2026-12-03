#pragma once

#include "skyrim_cinema/camera_profiles.h"
#include "skyrim_cinema/replay_buffer.h"

namespace skyrim_cinema {

struct NormalizedCropRect {
  float u0{0.0F};
  float v0{0.0F};
  float u1{1.0F};
  float v1{1.0F};

  [[nodiscard]] bool is_identity() const noexcept;
};

struct SolvedCameraPose {
  Vector3 position{};
  Vector3 rotation_degrees{};
  float pitch_rad{0.0F};
  float yaw_rad{0.0F};
  float roll_rad{0.0F};
  float anchor_yaw_rad{0.0F};
  float fov_degrees{60.0F};
  Vector3 look_target{};
  bool anchor_resolved{false};
  bool direct_orientation{false};
};

[[nodiscard]] Quaternion euler_xyz_to_quaternion(float pitch_x_rad,
                                                   float roll_y_rad,
                                                   float yaw_z_rad) noexcept;

/// Converts Skyrim actor Euler angles (`GetAngleX`, `GetAngleY`, clockwise
/// heading `GetAngleZ` where 0=+Y and +pi/2=+X) into a right-handed quaternion.
[[nodiscard]] Quaternion skyrim_euler_to_quaternion(float pitch_x_rad,
                                                    float roll_y_rad,
                                                    float cw_yaw_z_rad) noexcept;

[[nodiscard]] Vector3 rotate_vector_by_quaternion(const Quaternion &q,
                                                  const Vector3 &v) noexcept;

[[nodiscard]] SolvedCameraPose solve_camera_rig_pose(const CameraRig &rig,
                                                     const SceneFrame *frame,
                                                     const Vector3 &scene_origin,
                                                     double elapsed_seconds) noexcept;

[[nodiscard]] NormalizedCropRect
compute_virtual_camera_crop(const CameraRig &active_rig,
                            const CameraRig &primary_rig) noexcept;

} // namespace skyrim_cinema
