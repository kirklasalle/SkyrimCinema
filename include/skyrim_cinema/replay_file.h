#pragma once

#include "skyrim_cinema/replay_buffer.h"
#include "skyrim_cinema/spsc_queue.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace skyrim_cinema {

struct ReplayActorMeta {
  ActorId id{0};
  std::string name{};
};

struct ReplayFileHeader {
  std::uint32_t version{2};
  std::string take_id{};
  std::string profile_id{};
  std::string primary_camera_id{};
  Vector3 scene_origin{};
  std::vector<ReplayActorMeta> actors{};
  std::int64_t duration_us{0};
  std::uint64_t frame_count{0};
};

enum class ReplayReadStatus {
  ok,
  legacy_header_only,
  io_error,
  invalid_format,
};

/// Atomically writes a binary `.screplay` v2 file (`"SCRP2\0\0\0"`) using a
/// temporary file and rename.
[[nodiscard]] bool write_screplay_v2(const std::filesystem::path &path,
                                     const ReplayFileHeader &header,
                                     const std::vector<SceneFrame> &frames,
                                     std::string *out_error = nullptr);

/// Reads a `.screplay` v2 file (or detects legacy `"SCREPLAY1|"`) and records
/// validated frames into `out_buffer`.
[[nodiscard]] ReplayReadStatus
read_screplay_v2(const std::filesystem::path &path, ReplayFileHeader &out_header,
                 ReplayBuffer &out_buffer, std::string *out_error = nullptr);

/// Quickly probes header metadata from a `.screplay` v2 file without loading
/// every frame into a `ReplayBuffer`.
[[nodiscard]] ReplayReadStatus
probe_screplay_header(const std::filesystem::path &path,
                      ReplayFileHeader &out_header);

/// Lock-free producer/background-consumer capture session bridging Skyrim's
/// game update thread (`SpscQueue`) to `ReplayBuffer` and disk `.screplay` v2
/// persistence.
class ReplayCaptureSession {
public:
  ReplayCaptureSession() = default;
  ~ReplayCaptureSession();

  ReplayCaptureSession(const ReplayCaptureSession &) = delete;
  ReplayCaptureSession &operator=(const ReplayCaptureSession &) = delete;

  void start(std::string take_id, std::string profile_id,
             std::string primary_camera_id);

  /// Called on the game update thread (lock-free SPSC frame push).
  bool push_frame_from_game_thread(const SceneFrame &frame,
                                   const std::vector<ReplayActorMeta> &actor_names);

  bool stop_and_write(const std::filesystem::path &replay_path,
                      std::uint64_t *out_frame_count = nullptr,
                      std::string *out_error = nullptr);

  void shutdown() noexcept;

  [[nodiscard]] bool is_active() const noexcept;
  [[nodiscard]] std::uint64_t captured_frame_count() const noexcept;
  [[nodiscard]] std::optional<SceneFrame> latest_frame() const;

private:
  void worker_loop();

  SpscQueue<SceneFrame, 256> queue_{};
  mutable std::mutex mutex_{};
  std::condition_variable cv_{};
  std::thread worker_{};

  std::atomic<bool> active_{false};
  bool stop_requested_{false};
  std::string take_id_{};
  std::string profile_id_{};
  std::string primary_camera_id_{};
  Vector3 scene_origin_{};
  bool have_scene_origin_{false};
  std::vector<ReplayActorMeta> actor_metas_{};
  std::deque<SceneFrame> archived_frames_{};
  ReplayBuffer replay_buffer_{};
  std::atomic<std::uint64_t> frame_count_{0};
  std::optional<SceneFrame> latest_frame_{};
};

} // namespace skyrim_cinema
