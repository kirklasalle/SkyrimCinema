#include "skyrim_cinema/video_exporter.h"
#include "skyrim_cinema/video_compositor.h"
#include "skyrim_cinema/video_player.h"
#include "skyrim_cinema/video_recorder.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace skyrim_cinema
{
    namespace
    {
        std::uint32_t accent_for_take(std::string_view key) noexcept
        {
            std::uint32_t h = 2166136261U;
            for (const unsigned char c : key) {
                h ^= c;
                h *= 16777619U;
            }
            const std::uint8_t r = static_cast<std::uint8_t>(90U + ((h >> 16) % 140U));
            const std::uint8_t g = static_cast<std::uint8_t>(90U + ((h >> 8) % 140U));
            const std::uint8_t b = static_cast<std::uint8_t>(110U + (h % 140U));
            return (static_cast<std::uint32_t>(r) << 16) |
                   (static_cast<std::uint32_t>(g) << 8) |
                   static_cast<std::uint32_t>(b);
        }

        std::uint32_t bitrate_for_preset(QualityPreset preset) noexcept
        {
            switch (preset) {
            case QualityPreset::fast_preview:
                return 8'000'000U;
            case QualityPreset::high_quality:
                return 30'000'000U;
            case QualityPreset::balanced:
            default:
                return 16'000'000U;
            }
        }
    } // namespace

    VideoExporter::~VideoExporter()
    {
        cancel();
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    bool VideoExporter::start_export(
        const EditSequence& sequence,
        std::unordered_map<std::string, std::filesystem::path> take_mp4_map,
        const ExportConfig& cfg,
        const std::filesystem::path& output_path)
    {
        if (sequence.clips().empty() || sequence.duration() <= Timestamp::zero()) {
            std::lock_guard<std::mutex> lock(mutex_);
            progress_ = ExportProgress{
                false, true, false, false, 0, 0, "Cannot export an empty timeline.", output_path};
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (progress_.running) {
                return false;
            }
        }
        if (worker_.joinable()) {
            worker_.join();
        }

        const int fps = (cfg.fps == 24 || cfg.fps == 60) ? cfg.fps : 30;
        const double dur_sec = static_cast<double>(sequence.duration().count()) / 1'000'000.0;
        const auto total_frames = std::max<std::uint64_t>(
            1ULL, static_cast<std::uint64_t>(std::ceil(dur_sec * static_cast<double>(fps))));

        {
            std::lock_guard<std::mutex> lock(mutex_);
            cancel_requested_ = false;
            progress_ = ExportProgress{};
            progress_.running = true;
            progress_.total_frames = total_frames;
            progress_.output_path = output_path;
            progress_.message = "Starting background render (" + std::to_string(total_frames) + " frames)...";
        }

        worker_ = std::thread(
            &VideoExporter::worker_main,
            this,
            sequence,
            std::move(take_mp4_map),
            cfg,
            output_path);
        return true;
    }

    void VideoExporter::cancel()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (progress_.running) {
            cancel_requested_ = true;
        }
    }

    ExportProgress VideoExporter::progress() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return progress_;
    }

    void VideoExporter::worker_main(
        EditSequence sequence,
        std::unordered_map<std::string, std::filesystem::path> take_mp4_map,
        ExportConfig cfg,
        std::filesystem::path output_path)
    {
        const int width = std::clamp(cfg.width, 64, 3840) & ~1;
        const int height = std::clamp(cfg.height, 64, 2160) & ~1;
        const int fps = (cfg.fps == 24 || cfg.fps == 60) ? cfg.fps : 30;
        const std::uint64_t total_frames = progress().total_frames;

        VideoRecorder mp4_writer;
        std::string err;

        if (cfg.format == ExportFormat::mp4_h264_mf) {
            VideoRecorderConfig rcfg;
            rcfg.target_width = width;
            rcfg.target_height = height;
            rcfg.fps = fps;
            rcfg.bitrate_bps = bitrate_for_preset(cfg.preset);
            if (!mp4_writer.start(output_path, rcfg, &err)) {
                std::lock_guard<std::mutex> lock(mutex_);
                progress_.running = false;
                progress_.finished = true;
                progress_.succeeded = false;
                progress_.message = "MP4 writer init failed: " + err;
                return;
            }
        } else {
            std::error_code ec;
            std::filesystem::create_directories(output_path, ec);
            if (ec) {
                std::lock_guard<std::mutex> lock(mutex_);
                progress_.running = false;
                progress_.finished = true;
                progress_.succeeded = false;
                progress_.message = "Cannot create PNG sequence folder.";
                return;
            }
        }

        Mp4FrameCache primary_cache;
        Mp4FrameCache partner_cache;

        bool cancelled = false;
        bool write_ok = true;

        for (std::uint64_t f = 0; f < total_frames; ++f) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (cancel_requested_) {
                    cancelled = true;
                    break;
                }
            }

            const std::int64_t pts_us = static_cast<std::int64_t>(
                std::llround((static_cast<double>(f) * 1'000'000.0) / static_cast<double>(fps)));
            const Timestamp seq_t = std::min(
                Timestamp{pts_us},
                Timestamp{std::max<Timestamp::rep>(0, sequence.duration().count() - 1)});

            const auto samp = sequence.sample(seq_t);
            RgbaFrame primary_frame;
            RgbaFrame partner_frame;
            bool have_partner = false;

            if (samp.has_value()) {
                auto it = take_mp4_map.find(samp->take_id);
                if (it != take_mp4_map.end() && !it->second.empty()) {
                    (void)primary_cache.decode_at(it->second, samp->source_time, width, height, primary_frame);
                }
                if (!primary_frame.valid()) {
                    render_slate_rgba_frame(
                        width,
                        height,
                        accent_for_take(samp->take_id + samp->camera_id),
                        static_cast<double>(samp->source_time.count()) / 1'000'000.0,
                        primary_frame);
                }

                if (!samp->blend_partner_take_id.empty()) {
                    auto pit = take_mp4_map.find(samp->blend_partner_take_id);
                    if (pit != take_mp4_map.end() && !pit->second.empty()) {
                        have_partner = partner_cache.decode_at(
                            pit->second, samp->blend_partner_source_time, width, height, partner_frame);
                    }
                    if (!have_partner) {
                        render_slate_rgba_frame(
                            width,
                            height,
                            accent_for_take(samp->blend_partner_take_id),
                            static_cast<double>(samp->blend_partner_source_time.count()) / 1'000'000.0,
                            partner_frame);
                        have_partner = true;
                    }
                }
            } else {
                render_slate_rgba_frame(width, height, 0x304050U, 0.0, primary_frame);
            }

            RgbaFrame final_frame;
            if (samp.has_value()) {
                composite_transition_frame(
                    primary_frame,
                    have_partner ? &partner_frame : nullptr,
                    samp->active_transition,
                    samp->transition_progress,
                    samp->transition_is_outgoing,
                    samp->opacity,
                    final_frame);
            } else {
                final_frame = std::move(primary_frame);
            }

            if (cfg.format == ExportFormat::mp4_h264_mf) {
                if (!mp4_writer.push_cpu_frame(
                        final_frame.pixels.data(),
                        final_frame.width,
                        final_frame.height,
                        final_frame.width * 4,
                        false,
                        pts_us)) {
                    write_ok = false;
                    err = "Failed queuing frame to MP4 sink writer.";
                    break;
                }
            } else {
                char fname[64]{};
                std::snprintf(fname, sizeof(fname), "frame_%06llu.png", static_cast<unsigned long long>(f + 1));
                if (!write_png_rgba(final_frame, output_path / fname, &err)) {
                    write_ok = false;
                    break;
                }
            }

            std::lock_guard<std::mutex> lock(mutex_);
            progress_.current_frame = f + 1;
            progress_.message =
                "Rendering frame " + std::to_string(f + 1) + " / " + std::to_string(total_frames);
        }

        if (cfg.format == ExportFormat::mp4_h264_mf) {
            std::uint64_t final_bytes = 0;
            std::string stop_err;
            if (!mp4_writer.stop(&final_bytes, &stop_err) && write_ok) {
                write_ok = false;
                err = stop_err;
            }
        }

        std::lock_guard<std::mutex> lock(mutex_);
        progress_.running = false;
        progress_.finished = true;
        progress_.cancelled = cancelled;
        progress_.succeeded = (!cancelled && write_ok);
        if (cancelled) {
            progress_.message = "Export cancelled.";
        } else if (write_ok) {
            progress_.message = "Export complete: " + output_path.filename().string();
        } else {
            progress_.message = "Export failed: " + err;
        }
    }
} // namespace skyrim_cinema
