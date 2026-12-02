#include "skyrim_cinema/replay_file.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <system_error>

namespace skyrim_cinema {
namespace {

constexpr std::array<char, 8> kMagicV2 = {'S', 'C', 'R', 'P', '2', '\0', '\0', '\0'};
constexpr std::uintmax_t kMaxReplayFileBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxHeaderStringBytes = 64U * 1024U;
constexpr std::size_t kMaxActorMetaEntries = 64U;
constexpr float kMaxReplayCoordUnits = 1'000'000.0F;

[[nodiscard]] bool is_finite_vec3(const Vector3 &v) noexcept {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
         std::abs(v.x) <= kMaxReplayCoordUnits &&
         std::abs(v.y) <= kMaxReplayCoordUnits &&
         std::abs(v.z) <= kMaxReplayCoordUnits;
}

std::string random_hex_u64() {
  std::uint64_t val = 0;
  if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&val),
                      static_cast<ULONG>(sizeof(val)),
                      BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
    val = static_cast<std::uint64_t>(GetTickCount64()) ^
          (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32);
  }
  static constexpr char kHex[] = "0123456789abcdef";
  std::string hex(16, '0');
  for (std::size_t i = 0; i < 16; ++i) {
    hex[15 - i] = kHex[(val >> (i * 4)) & 0xF];
  }
  return hex;
}

[[nodiscard]] bool is_valid_quat(const Quaternion &q) noexcept {
  if (!std::isfinite(q.w) || !std::isfinite(q.x) || !std::isfinite(q.y) ||
      !std::isfinite(q.z)) {
    return false;
  }
  const float n2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
  return n2 > 1e-6F;
}

template <typename T>
bool write_pod(std::ostream &os, const T &val) {
  os.write(reinterpret_cast<const char *>(&val), sizeof(T));
  return static_cast<bool>(os);
}

template <typename T>
bool read_pod(std::istream &is, T &out) {
  is.read(reinterpret_cast<char *>(&out), sizeof(T));
  return static_cast<bool>(is);
}

bool write_string(std::ostream &os, const std::string &s) {
  const auto len = static_cast<std::uint32_t>(
      std::min<std::size_t>(s.size(), kMaxHeaderStringBytes));
  if (!write_pod(os, len)) {
    return false;
  }
  if (len > 0) {
    os.write(s.data(), static_cast<std::streamsize>(len));
  }
  return static_cast<bool>(os);
}

bool read_string(std::istream &is, std::string &out) {
  std::uint32_t len = 0;
  if (!read_pod(is, len) || len > kMaxHeaderStringBytes) {
    return false;
  }
  out.assign(len, '\0');
  if (len > 0) {
    is.read(out.data(), static_cast<std::streamsize>(len));
    if (!is) {
      return false;
    }
  }
  return true;
}

bool write_header_body(std::ostream &os, const ReplayFileHeader &header,
                       std::uint64_t frame_count) {
  os.write(kMagicV2.data(), static_cast<std::streamsize>(kMagicV2.size()));
  const std::uint32_t ver = 2U;
  if (!write_pod(os, ver) || !write_string(os, header.take_id) ||
      !write_string(os, header.profile_id) ||
      !write_string(os, header.primary_camera_id) ||
      !write_pod(os, header.scene_origin.x) ||
      !write_pod(os, header.scene_origin.y) ||
      !write_pod(os, header.scene_origin.z)) {
    return false;
  }
  const auto actor_meta_count = static_cast<std::uint32_t>(
      std::min<std::size_t>(header.actors.size(), kMaxActorMetaEntries));
  if (!write_pod(os, actor_meta_count)) {
    return false;
  }
  for (std::uint32_t i = 0; i < actor_meta_count; ++i) {
    if (!write_pod(os, header.actors[i].id) ||
        !write_string(os, header.actors[i].name)) {
      return false;
    }
  }
  if (!write_pod(os, header.duration_us) || !write_pod(os, frame_count)) {
    return false;
  }
  return static_cast<bool>(os);
}

ReplayReadStatus parse_header_stream(std::istream &is,
                                     ReplayFileHeader &out_header,
                                     std::string *out_error) {
  std::array<char, 8> magic{};
  is.read(magic.data(), static_cast<std::streamsize>(magic.size()));
  if (!is) {
    if (out_error) {
      *out_error = "Replay file is smaller than the 8-byte header magic.";
    }
    return ReplayReadStatus::invalid_format;
  }

  if (std::memcmp(magic.data(), "SCREPLAY", 8) == 0) {
    return ReplayReadStatus::legacy_header_only;
  }
  if (magic != kMagicV2) {
    if (out_error) {
      *out_error = "Unsupported .screplay magic header.";
    }
    return ReplayReadStatus::invalid_format;
  }

  out_header = ReplayFileHeader{};
  if (!read_pod(is, out_header.version) || out_header.version != 2U ||
      !read_string(is, out_header.take_id) ||
      !read_string(is, out_header.profile_id) ||
      !read_string(is, out_header.primary_camera_id) ||
      !read_pod(is, out_header.scene_origin.x) ||
      !read_pod(is, out_header.scene_origin.y) ||
      !read_pod(is, out_header.scene_origin.z) ||
      !is_finite_vec3(out_header.scene_origin)) {
    if (out_error) {
      *out_error = "Corrupt .screplay v2 header metadata.";
    }
    return ReplayReadStatus::invalid_format;
  }

  std::uint32_t actor_meta_count = 0;
  if (!read_pod(is, actor_meta_count) ||
      actor_meta_count > kMaxActorMetaEntries) {
    if (out_error) {
      *out_error = "Invalid actor metadata count in .screplay v2 header.";
    }
    return ReplayReadStatus::invalid_format;
  }
  out_header.actors.resize(actor_meta_count);
  for (std::uint32_t i = 0; i < actor_meta_count; ++i) {
    if (!read_pod(is, out_header.actors[i].id) ||
        !read_string(is, out_header.actors[i].name)) {
      if (out_error) {
        *out_error = "Corrupt actor metadata entry in .screplay v2 header.";
      }
      return ReplayReadStatus::invalid_format;
    }
  }

  if (!read_pod(is, out_header.duration_us) || out_header.duration_us < 0 ||
      !read_pod(is, out_header.frame_count) ||
      out_header.frame_count > static_cast<std::uint64_t>(kMaxFrames)) {
    if (out_error) {
      *out_error = "Invalid duration or frame count in .screplay v2 header.";
    }
    return ReplayReadStatus::invalid_format;
  }

  return ReplayReadStatus::ok;
}

} // namespace

bool write_screplay_v2(const std::filesystem::path &path,
                       const ReplayFileHeader &header,
                       const std::vector<SceneFrame> &frames,
                       std::string *out_error) {
  if (frames.size() > kMaxFrames) {
    if (out_error) {
      *out_error = "Replay frame count exceeds kMaxFrames.";
    }
    return false;
  }

  std::error_code ec;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      if (out_error) {
        *out_error = "Failed creating replay directory: " + ec.message();
      }
      return false;
    }
  }

  std::ostringstream os(std::ios::binary);
  ReplayFileHeader effective_hdr = header;
  effective_hdr.version = 2U;
  effective_hdr.frame_count = static_cast<std::uint64_t>(frames.size());
  if (effective_hdr.duration_us == 0 && !frames.empty()) {
    effective_hdr.duration_us = std::max<std::int64_t>(
        0, frames.back().timestamp.count() - frames.front().timestamp.count());
  }

  if (!write_header_body(os, effective_hdr, effective_hdr.frame_count)) {
    if (out_error) {
      *out_error = "Failed writing .screplay v2 header.";
    }
    return false;
  }

  for (const auto &f : frames) {
    const std::int64_t ts = f.timestamp.count();
    const auto acount = static_cast<std::uint32_t>(
        std::min<std::size_t>(f.actor_count, kMaxActors));
    if (!write_pod(os, ts) || !write_pod(os, acount)) {
      if (out_error) {
        *out_error = "Failed writing .screplay v2 frame header.";
      }
      return false;
    }
    for (std::uint32_t a = 0; a < acount; ++a) {
      const auto &act = f.actors[a];
      const std::uint8_t disc = act.discontinuity_before ? 1U : 0U;
      if (!write_pod(os, act.id) || !write_pod(os, act.location_id) ||
          !write_pod(os, act.position.x) || !write_pod(os, act.position.y) ||
          !write_pod(os, act.position.z) ||
          !write_pod(os, act.orientation.w) ||
          !write_pod(os, act.orientation.x) ||
          !write_pod(os, act.orientation.y) ||
          !write_pod(os, act.orientation.z) || !write_pod(os, disc)) {
        if (out_error) {
          *out_error = "Failed writing .screplay v2 actor transform.";
        }
        return false;
      }
    }
  }

  const std::string payload = os.str();
  const std::string pid = std::to_string(GetCurrentProcessId());
  std::filesystem::path tmp_path;
  HANDLE hfile = INVALID_HANDLE_VALUE;
  for (int attempt = 0; attempt < 16; ++attempt) {
    tmp_path = path;
    tmp_path += ".tmp-" + pid + "-" + random_hex_u64();
    hfile = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hfile != INVALID_HANDLE_VALUE) {
      break;
    }
    if (GetLastError() != ERROR_FILE_EXISTS) {
      if (out_error) {
        *out_error = "Cannot open temporary replay file for writing.";
      }
      return false;
    }
  }
  if (hfile == INVALID_HANDLE_VALUE) {
    if (out_error) {
      *out_error = "Cannot allocate unique temporary replay file.";
    }
    return false;
  }

  DWORD write_err = ERROR_SUCCESS;
  std::size_t written_total = 0;
  while (written_total < payload.size()) {
    const DWORD chunk = static_cast<DWORD>(
        std::min<std::size_t>(payload.size() - written_total, 1U << 20U));
    DWORD written = 0;
    if (!WriteFile(hfile, payload.data() + written_total, chunk, &written,
                   nullptr)) {
      write_err = GetLastError();
      break;
    }
    if (written == 0) {
      write_err = ERROR_WRITE_FAULT;
      break;
    }
    written_total += written;
  }
  if (write_err == ERROR_SUCCESS && !FlushFileBuffers(hfile)) {
    write_err = GetLastError();
  }
  if (!CloseHandle(hfile) && write_err == ERROR_SUCCESS) {
    write_err = GetLastError();
  }
  if (write_err == ERROR_SUCCESS &&
      !MoveFileExW(tmp_path.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    write_err = GetLastError();
  }
  if (write_err != ERROR_SUCCESS) {
    DeleteFileW(tmp_path.c_str());
    if (out_error) {
      *out_error = "Failed committing .screplay v2 atomic file rename (Windows error " +
                   std::to_string(write_err) + ").";
    }
    return false;
  }
  return true;
}

ReplayReadStatus probe_screplay_header(const std::filesystem::path &path,
                                       ReplayFileHeader &out_header) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) {
    return ReplayReadStatus::io_error;
  }
  const auto fsize = std::filesystem::file_size(path, ec);
  if (ec || fsize > kMaxReplayFileBytes) {
    return ReplayReadStatus::invalid_format;
  }
  std::ifstream is(path, std::ios::binary);
  if (!is) {
    return ReplayReadStatus::io_error;
  }
  return parse_header_stream(is, out_header, nullptr);
}

ReplayReadStatus read_screplay_v2(const std::filesystem::path &path,
                                  ReplayFileHeader &out_header,
                                  ReplayBuffer &out_buffer,
                                  std::string *out_error) {
  out_buffer.reset();
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) {
    if (out_error) {
      *out_error = "Replay file does not exist.";
    }
    return ReplayReadStatus::io_error;
  }
  const auto fsize = std::filesystem::file_size(path, ec);
  if (ec || fsize > kMaxReplayFileBytes) {
    if (out_error) {
      *out_error = "Replay file exceeds 256 MiB safety cap.";
    }
    return ReplayReadStatus::invalid_format;
  }

  std::ifstream is(path, std::ios::binary);
  if (!is) {
    if (out_error) {
      *out_error = "Cannot open replay file for reading.";
    }
    return ReplayReadStatus::io_error;
  }

  const ReplayReadStatus hdr_status =
      parse_header_stream(is, out_header, out_error);
  if (hdr_status != ReplayReadStatus::ok) {
    return hdr_status;
  }

  for (std::uint64_t i = 0; i < out_header.frame_count; ++i) {
    SceneFrame frame{};
    std::int64_t ts = 0;
    std::uint32_t acount = 0;
    if (!read_pod(is, ts) || ts < 0 || !read_pod(is, acount) ||
        acount > kMaxActors) {
      if (out_error) {
        *out_error = "Corrupt .screplay v2 frame payload.";
      }
      out_buffer.reset();
      return ReplayReadStatus::invalid_format;
    }
    frame.timestamp = Timestamp{ts};
    frame.actor_count = static_cast<std::size_t>(acount);

    for (std::uint32_t a = 0; a < acount; ++a) {
      auto &act = frame.actors[a];
      std::uint8_t disc = 0;
      if (!read_pod(is, act.id) || !read_pod(is, act.location_id) ||
          !read_pod(is, act.position.x) || !read_pod(is, act.position.y) ||
          !read_pod(is, act.position.z) || !read_pod(is, act.orientation.w) ||
          !read_pod(is, act.orientation.x) || !read_pod(is, act.orientation.y) ||
          !read_pod(is, act.orientation.z) || !read_pod(is, disc) ||
          !is_finite_vec3(act.position) || !is_valid_quat(act.orientation)) {
        if (out_error) {
          *out_error = "Non-finite actor transform in .screplay v2 frame.";
        }
        out_buffer.reset();
        return ReplayReadStatus::invalid_format;
      }
      act.discontinuity_before = (disc != 0U);
    }

    const RecordStatus rec_st = out_buffer.record(frame);
    if (rec_st != RecordStatus::recorded &&
        rec_st != RecordStatus::sample_too_soon) {
      if (out_error) {
        *out_error = "ReplayBuffer rejected invalid frame sequence.";
      }
      out_buffer.reset();
      return ReplayReadStatus::invalid_format;
    }
  }

  return ReplayReadStatus::ok;
}

ReplayCaptureSession::~ReplayCaptureSession() { shutdown(); }

void ReplayCaptureSession::start(std::string take_id, std::string profile_id,
                                 std::string primary_camera_id) {
  shutdown();

  SceneFrame dummy;
  while (queue_.try_pop(dummy)) {
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    take_id_ = std::move(take_id);
    profile_id_ = std::move(profile_id);
    primary_camera_id_ = std::move(primary_camera_id);
    scene_origin_ = Vector3{};
    have_scene_origin_ = false;
    actor_metas_.clear();
    archived_frames_.clear();
    replay_buffer_.reset();
    latest_frame_.reset();
    frame_count_.store(0ULL, std::memory_order_release);
    stop_requested_ = false;
    active_.store(true, std::memory_order_release);
    worker_ = std::thread(&ReplayCaptureSession::worker_loop, this);
  }
}

bool ReplayCaptureSession::push_frame_from_game_thread(
    const SceneFrame &frame, const std::vector<ReplayActorMeta> &actor_names) {
  if (!active_.load(std::memory_order_acquire)) {
    return false;
  }
  if (!actor_names.empty()) {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (lock.owns_lock()) {
      for (const auto &meta : actor_names) {
        auto it = std::find_if(actor_metas_.begin(), actor_metas_.end(),
                               [&](const ReplayActorMeta &m) {
                                 return m.id == meta.id;
                               });
        if (it == actor_metas_.end()) {
          if (actor_metas_.size() < kMaxActorMetaEntries) {
            actor_metas_.push_back(meta);
          }
        } else if (it->name.empty() && !meta.name.empty()) {
          it->name = meta.name;
        }
      }
    }
  }

  const bool pushed = queue_.try_push(frame);
  if (pushed) {
    cv_.notify_one();
  }
  return pushed;
}

void ReplayCaptureSession::worker_loop() {
  while (true) {
    SceneFrame frame{};
    bool got = false;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait_for(lock, std::chrono::milliseconds(15), [&]() {
        return stop_requested_ || !queue_.empty();
      });
      got = queue_.try_pop(frame);
      if (!got && stop_requested_) {
        break;
      }
    }

    while (got) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!have_scene_origin_ && frame.actor_count > 0) {
        scene_origin_ = frame.actors[0].position;
        have_scene_origin_ = true;
      }
      const RecordStatus st = replay_buffer_.record(frame);
      if (st == RecordStatus::recorded) {
        if (archived_frames_.size() >= kMaxFrames) {
          archived_frames_.pop_front();
        }
        archived_frames_.push_back(frame);
        latest_frame_ = frame;
        frame_count_.store(static_cast<std::uint64_t>(archived_frames_.size()),
                           std::memory_order_release);
      }
      got = queue_.try_pop(frame);
    }
  }
}

bool ReplayCaptureSession::stop_and_write(
    const std::filesystem::path &replay_path, std::uint64_t *out_frame_count,
    std::string *out_error) {
  std::thread to_join;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.load(std::memory_order_relaxed)) {
      if (out_frame_count) {
        *out_frame_count = 0ULL;
      }
      return true;
    }
    stop_requested_ = true;
    cv_.notify_all();
    to_join = std::move(worker_);
    active_.store(false, std::memory_order_release);
  }
  if (to_join.joinable()) {
    to_join.join();
  }

  ReplayFileHeader hdr;
  std::vector<SceneFrame> frames_copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    hdr.version = 2U;
    hdr.take_id = take_id_;
    hdr.profile_id = profile_id_;
    hdr.primary_camera_id = primary_camera_id_;
    hdr.scene_origin = scene_origin_;
    hdr.actors = actor_metas_;
    frames_copy.assign(archived_frames_.begin(), archived_frames_.end());
    hdr.frame_count = static_cast<std::uint64_t>(frames_copy.size());
    if (!frames_copy.empty()) {
      hdr.duration_us = std::max<std::int64_t>(
          0, frames_copy.back().timestamp.count() -
                 frames_copy.front().timestamp.count());
    }
  }

  if (out_frame_count) {
    *out_frame_count = hdr.frame_count;
  }
  return write_screplay_v2(replay_path, hdr, frames_copy, out_error);
}

void ReplayCaptureSession::shutdown() noexcept {
  try {
    std::thread to_join;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) && !worker_.joinable()) {
        return;
      }
      stop_requested_ = true;
      cv_.notify_all();
      to_join = std::move(worker_);
      active_.store(false, std::memory_order_release);
    }
    if (to_join.joinable()) {
      to_join.join();
    }
  } catch (...) {
  }
}

bool ReplayCaptureSession::is_active() const noexcept {
  return active_.load(std::memory_order_acquire);
}

std::uint64_t ReplayCaptureSession::captured_frame_count() const noexcept {
  return frame_count_.load(std::memory_order_acquire);
}

std::optional<SceneFrame> ReplayCaptureSession::latest_frame() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return latest_frame_;
}

} // namespace skyrim_cinema
