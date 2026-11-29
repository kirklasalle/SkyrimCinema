#pragma once

#include "skyrim_cinema/edit_sequence.h"
#include "skyrim_cinema/hotkey_config.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace skyrim_cinema
{
    struct ExportProgress
    {
        bool running{false};
        bool finished{false};
        bool succeeded{false};
        bool cancelled{false};
        std::uint64_t current_frame{0};
        std::uint64_t total_frames{0};
        std::string message{};
        std::filesystem::path output_path{};
    };

    /// Background non-destructive sequence renderer producing `.mp4` (H.264) or lossless `.png` sequences.
    class VideoExporter
    {
    public:
        VideoExporter() = default;
        ~VideoExporter();

        VideoExporter(const VideoExporter&) = delete;
        VideoExporter& operator=(const VideoExporter&) = delete;

        [[nodiscard]] bool start_export(
            const EditSequence& sequence,
            std::unordered_map<std::string, std::filesystem::path> take_mp4_map,
            const ExportConfig& cfg,
            const std::filesystem::path& output_path);

        void cancel();
        void shutdown() noexcept;
        [[nodiscard]] ExportProgress progress() const;

    private:
        void worker_main(
            EditSequence sequence,
            std::unordered_map<std::string, std::filesystem::path> take_mp4_map,
            ExportConfig cfg,
            std::filesystem::path output_path);

        mutable std::mutex mutex_;
        ExportProgress progress_{};
        bool cancel_requested_{false};
        std::thread worker_;
    };
} // namespace skyrim_cinema
