#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "skyrim_cinema/edit_sequence.h"

namespace skyrim_cinema {

struct AudioPlaybackTake {
    std::string take_id{};
    std::filesystem::path mp4_path{};
};

/// Normalized stereo peak levels in [0.0, 1.0].
struct StereoPeakLevels {
    float left{0.0F};
    float right{0.0F};
};

/// Computes instantaneous stereo L/R peak amplitude in [0.0, 1.0] from
/// interleaved 16-bit PCM frames without heap allocations.
[[nodiscard]] StereoPeakLevels compute_stereo_peak_levels(
    const std::vector<std::int16_t>& stereo_pcm) noexcept;

/// Mixes a 48 kHz 16-bit signed stereo PCM window starting at `timeline_start`
/// for `frame_count` frames (`2 * frame_count` interleaved L/R samples) across
/// `sequence`. Applies clip `speed`, `source_in`, `volume`, `muted`,
/// transition fades (`fade_black`, `fade_white`, `dip_black`,
/// `cross_dissolve`), and `master_volume` / `master_muted`.
void mix_timeline_pcm_window(
    const EditSequence& sequence,
    Timestamp timeline_start,
    std::size_t frame_count,
    const std::function<const std::vector<std::int16_t>*(const std::string& take_id)>& pcm_lookup,
    float master_volume,
    bool master_muted,
    std::vector<std::int16_t>& out_stereo_pcm);

/// Plays 48 kHz stereo PCM audio from decoded MP4 takes through the default
/// Windows WASAPI render device during steady 1.0x forward NLE playback.
class AudioPlaybackEngine {
public:
    AudioPlaybackEngine();
    ~AudioPlaybackEngine();

    AudioPlaybackEngine(const AudioPlaybackEngine&) = delete;
    AudioPlaybackEngine& operator=(const AudioPlaybackEngine&) = delete;

    void set_takes(std::vector<AudioPlaybackTake> takes);
    void set_sequence(EditSequence sequence);

    void update_playback_state(bool active,
                               bool sequence_mode,
                               std::string source_take_id,
                               Timestamp playhead,
                               float master_volume,
                               bool master_muted);

    void stop();
    void invalidate_file(const std::filesystem::path& mp4_path);
    void shutdown();

    [[nodiscard]] bool is_playing() const noexcept;
    [[nodiscard]] StereoPeakLevels current_peak_levels() const noexcept;
    [[nodiscard]] std::string last_error() const;

private:
    struct CachedPcm {
        std::filesystem::path path{};
        std::vector<std::int16_t> pcm_48k_stereo{};
        std::uint64_t last_used_tick{0};
    };

    void worker_loop();
    const std::vector<std::int16_t>* get_or_decode_pcm(const std::filesystem::path& mp4_path);
    void evict_lru_if_needed();

    mutable std::mutex mutex_{};
    std::condition_variable cv_{};
    std::condition_variable invalidate_cv_{};
    std::thread worker_{};
    bool started_{false};
    bool stop_requested_{false};

    bool active_{false};
    bool sequence_mode_{true};
    std::string source_take_id_{};
    Timestamp desired_playhead_{Timestamp::zero()};
    std::uint64_t ui_update_seq_{0};
    float master_volume_{1.0F};
    bool master_muted_{false};

    std::vector<AudioPlaybackTake> takes_{};
    EditSequence sequence_{};

    std::vector<std::filesystem::path> pending_invalidates_{};
    std::uint64_t invalidate_gen_{0};

    std::atomic<bool> playing_{false};
    std::atomic<float> peak_left_{0.0F};
    std::atomic<float> peak_right_{0.0F};
    std::string last_error_{};

    std::vector<CachedPcm> pcm_cache_{};
    std::uint64_t cache_tick_{0};
};

}  // namespace skyrim_cinema
