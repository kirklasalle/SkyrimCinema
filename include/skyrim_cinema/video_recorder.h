#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct IDXGISwapChain;

namespace skyrim_cinema
{
    struct VideoRecorderConfig
    {
        int target_width{1280};
        int target_height{720};
        int fps{30};
        std::uint32_t bitrate_bps{16'000'000};
        bool enable_audio{false};
        std::uint32_t audio_bitrate_bps{192'000};
    };

    struct VideoRecorderStats
    {
        bool active{false};
        bool audio_enabled{false};
        bool hardware_h264_active{false};
        std::size_t queue_depth{0};
        std::uint64_t frames_encoded{0};
        std::uint64_t frames_dropped{0};
        std::uint64_t audio_frames_encoded{0};
        std::uint64_t bytes_on_disk{0};
        double encoded_seconds{0.0};
        std::string last_error{};
    };

    /// Real-time DX11 backbuffer -> background Media Foundation H.264 `.mp4` writer.
    class VideoRecorder
    {
    public:
        VideoRecorder() = default;
        ~VideoRecorder();

        VideoRecorder(const VideoRecorder&) = delete;
        VideoRecorder& operator=(const VideoRecorder&) = delete;

        [[nodiscard]] bool start(
            const std::filesystem::path& mp4_path,
            const VideoRecorderConfig& cfg,
            std::string* out_error = nullptr);

        /// Queues a top-down CPU RGBA or BGRA frame for background H.264 encoding.
        /// Set `allow_drop=true` on real-time DX11 capture paths so encoding backpressure never stalls gameplay.
        [[nodiscard]] bool push_cpu_frame(
            const std::uint8_t* src_pixels,
            int src_w,
            int src_h,
            int src_pitch,
            bool src_is_bgra,
            std::int64_t pts_us,
            bool allow_drop = false);

        /// Queues interleaved 48 kHz 16-bit signed stereo PCM audio frames for AAC muxing.
        [[nodiscard]] bool push_audio_pcm(
            const std::int16_t* interleaved_48k_stereo,
            std::size_t frame_count,
            bool allow_drop = false);

        /// Copies the clean Skyrim swapchain backbuffer via a 3-slot non-blocking staging ring.
        void capture_dx11_backbuffer(
            ID3D11Device* device,
            ID3D11DeviceContext* context,
            IDXGISwapChain* swap_chain,
            std::int64_t pts_us);

        /// Releases DX11 staging textures cleanly on swapchain ResizeBuffers.
        void on_resize_buffers() noexcept;

        /// Adjusts DX11 staging ring target slot count (clamped 2..3 for VRAM governor).
        void set_desired_staging_slots(int slots) noexcept;

        [[nodiscard]] bool stop(
            std::uint64_t* out_file_bytes = nullptr,
            std::string* out_error = nullptr);

        [[nodiscard]] VideoRecorderStats stats() const;
        [[nodiscard]] const VideoRecorderConfig& config() const noexcept { return config_; }

    private:
        struct QueuedFrame
        {
            std::int64_t pts_us{0};
            std::vector<std::uint8_t> bgra32; // dst_w * dst_h * 4 top-down
        };

        struct QueuedAudio
        {
            std::int64_t pts_hns{0};
            std::int64_t dur_hns{0};
            std::size_t frame_count{0};
            std::vector<std::int16_t> pcm; // interleaved 48kHz stereo
        };

        void release_staging_textures() noexcept;
        void worker_main(std::filesystem::path mp4_path);

        VideoRecorderConfig config_{};
        std::filesystem::path mp4_path_;

        mutable std::mutex mutex_;
        std::condition_variable cv_;
        std::condition_variable cv_space_;
        std::condition_variable init_cv_;
        std::deque<QueuedFrame> queue_;
        std::deque<QueuedAudio> audio_queue_;
        std::vector<std::vector<std::uint8_t>> free_frame_buffers_;
        std::thread worker_;

        bool worker_init_done_{false};
        bool worker_init_ok_{false};
        bool audio_stream_ready_{false};
        bool hardware_encoder_active_{false};
        bool stop_requested_{false};
        std::atomic<bool> active_{false};
        std::atomic<int> desired_staging_slots_{3};

        std::uint64_t frames_encoded_{0};
        std::uint64_t frames_dropped_{0};
        std::uint64_t audio_frames_queued_{0};
        std::uint64_t audio_frames_encoded_{0};
        std::uint64_t bytes_on_disk_{0};
        std::int64_t first_pts_us_{-1};
        std::int64_t last_pts_us_{-1};
        std::int64_t last_captured_pts_us_{-1};
        std::string last_error_;

        // DX11 staging ring (2..3 slots; touched only on DX11 thread under owner guard).
        ID3D11Texture2D* staging_[3]{nullptr, nullptr, nullptr};
        std::int64_t staging_pts_[3]{-1, -1, -1};
        bool staging_occupied_[3]{false, false, false};
        int staging_slot_count_{0};
        int staging_width_{0};
        int staging_height_{0};
        int staging_format_{0};
        int staging_write_idx_{0};
    };
} // namespace skyrim_cinema
