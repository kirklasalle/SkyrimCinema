#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace skyrim_cinema
{
    /// Captures live 48 kHz 16-bit stereo PCM audio exclusively from the target
    /// process tree (default: current Skyrim process) via WASAPI Process Loopback.
    class GameAudioCapture
    {
    public:
        static constexpr std::uint32_t kSampleRate = 48000U;
        static constexpr std::uint16_t kChannels = 2U;
        static constexpr std::uint16_t kBitsPerSample = 16U;

        using PcmCallback = std::function<void(const std::int16_t* interleaved_pcm, std::size_t frame_count)>;

        GameAudioCapture() = default;
        ~GameAudioCapture();

        GameAudioCapture(const GameAudioCapture&) = delete;
        GameAudioCapture& operator=(const GameAudioCapture&) = delete;

        /// Starts capturing audio from `target_pid` (0 defaults to `GetCurrentProcessId()`).
        /// Non-fatal if WASAPI Process Loopback is unavailable (returns false with diagnostic).
        [[nodiscard]] bool start(std::uint32_t target_pid, PcmCallback callback, std::string* out_error = nullptr);

        void set_paused(bool paused) noexcept { paused_.store(paused); }
        void stop() noexcept;

        [[nodiscard]] bool is_active() const noexcept { return active_.load(); }
        [[nodiscard]] std::uint64_t frames_captured() const noexcept { return frames_captured_.load(); }
        [[nodiscard]] std::string last_error() const;

    private:
        void worker_main(std::uint32_t target_pid, PcmCallback callback);

        mutable std::mutex mutex_;
        std::atomic<bool> active_{false};
        std::atomic<bool> paused_{false};
        std::atomic<bool> stop_requested_{false};
        std::atomic<bool> init_done_{false};
        std::atomic<bool> init_ok_{false};
        std::atomic<std::uint64_t> frames_captured_{0};
        std::string last_error_;
        std::thread worker_;
    };
} // namespace skyrim_cinema
