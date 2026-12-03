#pragma once

#include "skyrim_cinema/edit_sequence.h"
#include "skyrim_cinema/video_compositor.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;

namespace skyrim_cinema
{
    struct PreviewFrameRequest
    {
        std::filesystem::path primary_mp4;
        Timestamp primary_time{};
        float primary_u0{0.0F};
        float primary_v0{0.0F};
        float primary_u1{1.0F};
        float primary_v1{1.0F};
        std::filesystem::path partner_mp4;
        Timestamp partner_time{};
        float partner_u0{0.0F};
        float partner_v0{0.0F};
        float partner_u1{1.0F};
        float partner_v1{1.0F};
        TransitionType transition{TransitionType::none};
        float transition_progress{0.0F};
        bool transition_is_outgoing{false};
        float opacity{1.0F};
    };

    /// Reusable Media Foundation reader cache for fast sequential/random `.mp4` decoding
    /// on a dedicated COM/MF-initialized worker thread.
    class Mp4FrameCache
    {
    public:
        Mp4FrameCache();
        ~Mp4FrameCache();

        Mp4FrameCache(const Mp4FrameCache&) = delete;
        Mp4FrameCache& operator=(const Mp4FrameCache&) = delete;

        [[nodiscard]] bool decode_at(
            const std::filesystem::path& mp4_path,
            Timestamp time,
            int max_w,
            int max_h,
            RgbaFrame& out_frame) noexcept;
        void clear() noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    /// Synchronous helper backed by Media Foundation `IMFSourceReader` (usable offline in CTest).
    [[nodiscard]] bool decode_mp4_frame_at(
        const std::filesystem::path& mp4_path,
        Timestamp time,
        int max_w,
        int max_h,
        RgbaFrame& out_frame,
        std::string* out_error = nullptr) noexcept;

    /// Asynchronous coalesced `.mp4` decoder + DX11 dynamic texture uploader for the NLE Video Monitor.
    class VideoPlayer
    {
    public:
        VideoPlayer();
        ~VideoPlayer();

        VideoPlayer(const VideoPlayer&) = delete;
        VideoPlayer& operator=(const VideoPlayer&) = delete;

        /// Coalesces a decode request (latest-wins so scrubbing never builds a backlog).
        void request_frame(const PreviewFrameRequest& req);

        /// Releases any cached reader handle pointing to `path` before deletion or overwrite.
        void invalidate_file(const std::filesystem::path& path);

        /// Called on the DX11 render thread before `ImGui::NewFrame()`.
        void upload_to_dx11(ID3D11Device* device, ID3D11DeviceContext* context) noexcept;

        /// Frees D3D11 texture/SRV resources cleanly.
        void release_dx11_resources() noexcept;

        /// Sets maximum NLE preview decode dimensions (960x540 normal, 640x360 elevated/critical).
        void set_max_preview_size(int max_w, int max_h) noexcept;

        /// Stops background decode worker and releases DX11 GPU resources safely before DLL unload.
        void shutdown() noexcept;

        [[nodiscard]] void* srv_texture_id() const noexcept { return srv_; }
        [[nodiscard]] int texture_width() const noexcept { return tex_width_; }
        [[nodiscard]] int texture_height() const noexcept { return tex_height_; }
        [[nodiscard]] bool has_valid_frame() const noexcept { return has_uploaded_frame_ && srv_ != nullptr; }
        [[nodiscard]] bool copy_current_frame(RgbaFrame& out_frame) const;
        [[nodiscard]] std::string status_text() const;

    private:
        struct ReaderState;

        void worker_main();

        mutable std::mutex mutex_;
        std::condition_variable cv_;
        std::condition_variable invalidate_cv_;
        bool shutdown_{false};
        bool request_pending_{false};
        PreviewFrameRequest pending_req_{};
        PreviewFrameRequest last_dispatched_{};
        bool has_last_dispatched_{false};
        std::vector<std::filesystem::path> invalidate_queue_;
        std::uint64_t invalidate_generation_{0};
        std::uint64_t invalidate_completed_generation_{0};

        RgbaFrame staged_rgba_;
        std::uint64_t staged_generation_{0};
        std::uint64_t uploaded_generation_{0};
        std::string status_text_;

        std::thread worker_;

        // DX11 thread-only GPU resources.
        ID3D11Texture2D* texture_{nullptr};
        ID3D11ShaderResourceView* srv_{nullptr};
        int tex_width_{0};
        int tex_height_{0};
        bool has_uploaded_frame_{false};
        std::atomic<int> max_preview_w_{960};
        std::atomic<int> max_preview_h_{540};
    };
} // namespace skyrim_cinema
