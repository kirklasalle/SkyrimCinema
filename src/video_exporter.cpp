#include "skyrim_cinema/video_exporter.h"
#include "skyrim_cinema/video_compositor.h"
#include "skyrim_cinema/video_player.h"
#include "skyrim_cinema/video_recorder.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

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

        struct ClipAudioSpan
        {
            std::int64_t tl_start_us{0};
            std::int64_t tl_end_us{0};
            EditClip clip;
            std::vector<std::int16_t> pcm_48k_stereo;
        };

        void sample_pcm_at(
            const ClipAudioSpan& span,
            std::int64_t src_rel_us,
            float gain,
            float& mix_l,
            float& mix_r) noexcept
        {
            if (gain <= 0.0001F || span.pcm_48k_stereo.size() < 2ULL || src_rel_us < 0) {
                return;
            }
            const std::size_t total_frames = span.pcm_48k_stereo.size() / 2ULL;
            const double frame_pos = (static_cast<double>(src_rel_us) * 48000.0) / 1'000'000.0;
            const auto f0 = static_cast<std::size_t>(frame_pos);
            if (f0 >= total_frames) {
                return;
            }
            const std::size_t f1 = (f0 + 1U < total_frames) ? (f0 + 1U) : f0;
            const double frac = frame_pos - static_cast<double>(f0);
            const double l =
                (static_cast<double>(span.pcm_48k_stereo[f0 * 2ULL]) * (1.0 - frac) +
                 static_cast<double>(span.pcm_48k_stereo[f1 * 2ULL]) * frac) /
                32768.0;
            const double r =
                (static_cast<double>(span.pcm_48k_stereo[f0 * 2ULL + 1ULL]) * (1.0 - frac) +
                 static_cast<double>(span.pcm_48k_stereo[f1 * 2ULL + 1ULL]) * frac) /
                32768.0;
            mix_l += static_cast<float>(l) * gain;
            mix_r += static_cast<float>(r) * gain;
        }

        void mix_audio_slice(
            const std::vector<ClipAudioSpan>& spans,
            std::size_t& cursor_idx,
            std::uint64_t sample_start,
            std::uint64_t sample_end,
            float master_gain,
            double seq_dur_sec,
            float master_fade_in_sec,
            float master_fade_out_sec,
            std::vector<std::int16_t>& out_pcm)
        {
            const std::size_t frames = static_cast<std::size_t>(sample_end - sample_start);
            out_pcm.assign(frames * 2ULL, 0);
            if (frames == 0 || spans.empty()) {
                return;
            }

            for (std::size_t i = 0; i < frames; ++i) {
                const std::int64_t t_us =
                    static_cast<std::int64_t>(((sample_start + i) * 1'000'000ULL) / 48000ULL);
                while (cursor_idx + 1ULL < spans.size() && t_us >= spans[cursor_idx].tl_end_us) {
                    ++cursor_idx;
                }
                const ClipAudioSpan& cur = spans[cursor_idx];
                if (t_us < cur.tl_start_us || t_us >= cur.tl_end_us) {
                    continue;
                }

                const std::int64_t local_us = t_us - cur.tl_start_us;
                const std::int64_t dur_us = std::max<std::int64_t>(1, cur.tl_end_us - cur.tl_start_us);
                const std::int64_t half_dur_us = dur_us / 2;
                const std::int64_t in_dur_us =
                    std::min<std::int64_t>(cur.clip.transition_in.duration.count(), half_dur_us);
                const std::int64_t out_dur_us =
                    std::min<std::int64_t>(cur.clip.transition_out.duration.count(), half_dur_us);

                float primary_gain = cur.clip.muted ? 0.0F : std::clamp(cur.clip.volume, 0.0F, 2.0F);
                float partner_gain = 0.0F;
                std::size_t partner_idx = cursor_idx;
                std::int64_t partner_rel_us = 0;

                if (cur.clip.transition_in.type != TransitionType::none &&
                    in_dur_us > 0 && local_us < in_dur_us) {
                    const float p = std::clamp(
                        static_cast<float>(local_us) / static_cast<float>(in_dur_us), 0.0F, 1.0F);
                    if (cur.clip.transition_in.type == TransitionType::cross_dissolve && cursor_idx > 0) {
                        primary_gain *= p;
                        const ClipAudioSpan& prev = spans[cursor_idx - 1ULL];
                        if (!prev.clip.muted && !prev.pcm_48k_stereo.empty()) {
                            partner_idx = cursor_idx - 1ULL;
                            partner_gain = std::clamp(prev.clip.volume, 0.0F, 2.0F) * (1.0F - p);
                            const std::int64_t tail_us = in_dur_us - local_us;
                            const std::int64_t prev_span_us =
                                (prev.clip.source_out - prev.clip.source_in).count();
                            partner_rel_us = std::max<std::int64_t>(
                                0, prev_span_us - static_cast<std::int64_t>(
                                    std::llround(static_cast<double>(tail_us) * prev.clip.speed)));
                        }
                    } else if (cur.clip.transition_in.type == TransitionType::dip_black) {
                        primary_gain *= std::abs(2.0F * p - 1.0F);
                    } else if (cur.clip.transition_in.type == TransitionType::fade_black ||
                               cur.clip.transition_in.type == TransitionType::fade_white) {
                        primary_gain *= p;
                    }
                } else if (cur.clip.transition_out.type != TransitionType::none &&
                           out_dur_us > 0 && local_us >= (dur_us - out_dur_us)) {
                    const float p = std::clamp(
                        static_cast<float>(local_us - (dur_us - out_dur_us)) / static_cast<float>(out_dur_us),
                        0.0F,
                        1.0F);
                    if (cur.clip.transition_out.type == TransitionType::cross_dissolve &&
                        cursor_idx + 1ULL < spans.size()) {
                        primary_gain *= (1.0F - p);
                        const ClipAudioSpan& next = spans[cursor_idx + 1ULL];
                        if (!next.clip.muted && !next.pcm_48k_stereo.empty()) {
                            partner_idx = cursor_idx + 1ULL;
                            partner_gain = std::clamp(next.clip.volume, 0.0F, 2.0F) * p;
                            const std::int64_t head_us = local_us - (dur_us - out_dur_us);
                            partner_rel_us = static_cast<std::int64_t>(
                                std::llround(static_cast<double>(head_us) * next.clip.speed));
                        }
                    } else if (cur.clip.transition_out.type == TransitionType::dip_black) {
                        primary_gain *= std::abs(2.0F * p - 1.0F);
                    } else if (cur.clip.transition_out.type == TransitionType::fade_black ||
                               cur.clip.transition_out.type == TransitionType::fade_white) {
                        primary_gain *= (1.0F - p);
                    }
                }

                float mix_l = 0.0F;
                float mix_r = 0.0F;
                const std::int64_t primary_rel_us = static_cast<std::int64_t>(
                    std::llround(static_cast<double>(local_us) * cur.clip.speed));
                sample_pcm_at(cur, primary_rel_us, primary_gain, mix_l, mix_r);
                if (partner_gain > 0.0001F && partner_idx != cursor_idx) {
                    sample_pcm_at(spans[partner_idx], partner_rel_us, partner_gain, mix_l, mix_r);
                }

                const double aud_t = static_cast<double>(sample_start + i) / 48000.0;
                float env_gain = master_gain;
                if (master_fade_in_sec > 0.01F && aud_t < static_cast<double>(master_fade_in_sec)) {
                    env_gain *= std::clamp(
                        static_cast<float>(aud_t / static_cast<double>(master_fade_in_sec)),
                        0.0F,
                        1.0F);
                }
                if (master_fade_out_sec > 0.01F &&
                    (seq_dur_sec - aud_t) < static_cast<double>(master_fade_out_sec)) {
                    env_gain *= std::clamp(
                        static_cast<float>((seq_dur_sec - aud_t) / static_cast<double>(master_fade_out_sec)),
                        0.0F,
                        1.0F);
                }
                mix_l *= env_gain;
                mix_r *= env_gain;

                const float clamped_l = std::clamp(mix_l, -1.0F, 1.0F);
                const float clamped_r = std::clamp(mix_r, -1.0F, 1.0F);
                out_pcm[i * 2ULL] = static_cast<std::int16_t>(std::lround(clamped_l * 32767.0F));
                out_pcm[i * 2ULL + 1ULL] = static_cast<std::int16_t>(std::lround(clamped_r * 32767.0F));
            }
        }
    } // namespace

    VideoExporter::~VideoExporter()
    {
        shutdown();
    }

    void VideoExporter::shutdown() noexcept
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
        return start_export(sequence, std::move(take_mp4_map), {}, cfg, output_path);
    }

    bool VideoExporter::start_export(
        const EditSequence& sequence,
        std::unordered_map<std::string, std::filesystem::path> take_mp4_map,
        std::unordered_map<std::string, ExportCameraSource> camera_source_map,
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
            std::move(camera_source_map),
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

    void VideoExporter::set_yield_ms(int yield_ms) noexcept
    {
        yield_ms_.store(std::clamp(yield_ms, 0, 25), std::memory_order_relaxed);
    }

    ExportProgress VideoExporter::progress() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return progress_;
    }

    void VideoExporter::worker_main(
        EditSequence sequence,
        std::unordered_map<std::string, std::filesystem::path> take_mp4_map,
        std::unordered_map<std::string, ExportCameraSource> camera_source_map,
        ExportConfig cfg,
        std::filesystem::path output_path)
    {
        struct BackgroundIoPriorityGuard {
            bool bg_mode{false};
            BackgroundIoPriorityGuard() noexcept {
                (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                bg_mode = (SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != FALSE);
            }
            ~BackgroundIoPriorityGuard() {
                if (bg_mode) {
                    (void)SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
                }
            }
        } io_priority_guard;

        const int width = std::clamp(cfg.width, 64, 3840) & ~1;
        const int height = std::clamp(cfg.height, 64, 2160) & ~1;
        const int fps = (cfg.fps == 24 || cfg.fps == 60) ? cfg.fps : 30;
        const std::uint64_t total_frames = progress().total_frames;

        auto resolve_source = [&](const std::string& take_id,
                                  const std::string& camera_id) -> ExportCameraSource {
            if (!camera_id.empty()) {
                const std::string key = take_id + "|" + camera_id;
                const auto cit = camera_source_map.find(key);
                if (cit != camera_source_map.end()) {
                    ExportCameraSource res = cit->second;
                    if (res.mp4_path.empty()) {
                        const auto tit = take_mp4_map.find(take_id);
                        if (tit != take_mp4_map.end()) {
                            res.mp4_path = tit->second;
                        }
                    }
                    return res;
                }
            }
            ExportCameraSource fallback;
            const auto tit = take_mp4_map.find(take_id);
            if (tit != take_mp4_map.end()) {
                fallback.mp4_path = tit->second;
            }
            return fallback;
        };

        auto is_crop_active = [](const ExportCameraSource& src) noexcept -> bool {
            return src.u0 > 0.001F || src.v0 > 0.001F || src.u1 < 0.999F || src.v1 < 0.999F;
        };

        VideoRecorder mp4_writer;
        std::string err;
        std::vector<ClipAudioSpan> audio_spans;
        bool export_audio_enabled = false;

        if (cfg.format == ExportFormat::mp4_h264_mf && cfg.include_game_audio) {
            std::int64_t tl_cursor_us = 0;
            audio_spans.reserve(sequence.clips().size());
            for (const auto& clip : sequence.clips()) {
                ClipAudioSpan span;
                span.tl_start_us = tl_cursor_us;
                const std::int64_t clip_tl_us = clip_timeline_duration(clip).count();
                span.tl_end_us = tl_cursor_us + clip_tl_us;
                span.clip = clip;
                tl_cursor_us = span.tl_end_us;

                const ExportCameraSource resolved = resolve_source(clip.take_id, clip.camera_id);
                bool decoded = false;
                if (!resolved.mp4_path.empty()) {
                    const Mp4Metadata meta = probe_mp4_metadata(resolved.mp4_path);
                    if (meta.has_audio) {
                        if (decode_mp4_audio_segment(resolved.mp4_path, clip.source_in, clip.source_out, span.pcm_48k_stereo) &&
                            !span.pcm_48k_stereo.empty()) {
                            decoded = true;
                            export_audio_enabled = true;
                        }
                    }
                }
                if (!decoded) {
                    auto it = take_mp4_map.find(clip.take_id);
                    if (it != take_mp4_map.end() && !it->second.empty() && it->second != resolved.mp4_path) {
                        const Mp4Metadata meta = probe_mp4_metadata(it->second);
                        if (meta.has_audio) {
                            if (decode_mp4_audio_segment(it->second, clip.source_in, clip.source_out, span.pcm_48k_stereo) &&
                                !span.pcm_48k_stereo.empty()) {
                                export_audio_enabled = true;
                            }
                        }
                    }
                }
                audio_spans.push_back(std::move(span));
            }
        }

        if (cfg.format == ExportFormat::mp4_h264_mf) {
            VideoRecorderConfig rcfg;
            rcfg.target_width = width;
            rcfg.target_height = height;
            rcfg.fps = fps;
            rcfg.bitrate_bps = bitrate_for_preset(cfg.preset);
            rcfg.enable_audio = export_audio_enabled;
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
        std::size_t audio_cursor_idx = 0;
        std::vector<std::int16_t> audio_slice_pcm;
        const bool mux_audio = (cfg.format == ExportFormat::mp4_h264_mf &&
                                export_audio_enabled &&
                                mp4_writer.stats().audio_enabled);
        float effective_master_gain = std::clamp(cfg.master_audio_gain, 0.0F, 2.0F);
        if (mux_audio && cfg.audio_normalize_peak) {
            float peak_amp = 0.0F;
            for (const auto& span : audio_spans) {
                if (span.clip.muted || span.pcm_48k_stereo.empty()) {
                    continue;
                }
                const float c_vol = std::clamp(span.clip.volume, 0.0F, 2.0F);
                if (c_vol <= 0.0001F) {
                    continue;
                }
                for (const std::int16_t s : span.pcm_48k_stereo) {
                    const int mag = (s == -32768) ? 32768 : std::abs(static_cast<int>(s));
                    const float weighted = (static_cast<float>(mag) / 32768.0F) * c_vol;
                    if (weighted > peak_amp) {
                        peak_amp = weighted;
                    }
                }
            }
            if (peak_amp > 0.001F) {
                // -1.0 dBFS target ceiling (10^(-1/20) = 0.89125)
                const float norm_gain = std::clamp(0.89125F / peak_amp, 0.10F, 4.0F);
                effective_master_gain = std::clamp(effective_master_gain * norm_gain, 0.0F, 4.0F);
            }
        }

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
                const ExportCameraSource prim_src = resolve_source(samp->take_id, samp->camera_id);
                if (!prim_src.mp4_path.empty()) {
                    const int dec_w = is_crop_active(prim_src) ? std::min(1920, std::max(width, width * 2)) : width;
                    const int dec_h = is_crop_active(prim_src) ? std::min(2160, std::max(height, height * 2)) : height;
                    if (primary_cache.decode_at(prim_src.mp4_path, samp->source_time, dec_w, dec_h, primary_frame) &&
                        is_crop_active(prim_src)) {
                        crop_and_scale_rgba_frame(
                            primary_frame,
                            prim_src.u0, prim_src.v0, prim_src.u1, prim_src.v1,
                            width, height,
                            primary_frame);
                    }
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
                    const ExportCameraSource part_src = resolve_source(
                        samp->blend_partner_take_id,
                        samp->blend_partner_camera_id);
                    if (!part_src.mp4_path.empty()) {
                        const int dec_w = is_crop_active(part_src) ? std::min(1920, std::max(width, width * 2)) : width;
                        const int dec_h = is_crop_active(part_src) ? std::min(2160, std::max(height, height * 2)) : height;
                        have_partner = partner_cache.decode_at(
                            part_src.mp4_path, samp->blend_partner_source_time, dec_w, dec_h, partner_frame);
                        if (have_partner && is_crop_active(part_src)) {
                            crop_and_scale_rgba_frame(
                                partner_frame,
                                part_src.u0, part_src.v0, part_src.u1, part_src.v1,
                                width, height,
                                partner_frame);
                        }
                    }
                    if (!have_partner) {
                        render_slate_rgba_frame(
                            width,
                            height,
                            accent_for_take(samp->blend_partner_take_id + samp->blend_partner_camera_id),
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

            // Track D: Title / Lower-Third Burn-In & Master Fade-In/Out Video Envelope
            const double seq_dur_sec = static_cast<double>(sequence.duration().count()) / 1'000'000.0;
            const double frame_t_sec = static_cast<double>(pts_us) / 1'000'000.0;
            const double title_start_s = std::clamp(static_cast<double>(cfg.title_start_sec), 0.0, 120.0);
            const double title_dur_s = static_cast<double>(cfg.title_duration_sec);
            const double title_end_s = title_start_s + title_dur_s;
            if (!cfg.title_text.empty() && title_dur_s > 0.1 &&
                frame_t_sec >= title_start_s && frame_t_sec <= title_end_s) {
                const float fade_ramp = std::clamp(cfg.title_fade_sec, 0.0F, 3.0F);
                const float in_alpha = (fade_ramp > 0.01F)
                    ? std::clamp(static_cast<float>(frame_t_sec - title_start_s) / fade_ramp, 0.0F, 1.0F)
                    : 1.0F;
                const float out_alpha = (fade_ramp > 0.01F)
                    ? std::clamp(static_cast<float>(title_end_s - frame_t_sec) / fade_ramp, 0.0F, 1.0F)
                    : 1.0F;
                const float t_alpha = std::min(in_alpha, out_alpha);
                TitleOverlaySpec spec;
                spec.headline = cfg.title_text;
                spec.subtitle = cfg.title_subtitle;
                spec.position_mode = cfg.title_position;
                spec.offset_x_pct = cfg.title_offset_x_pct;
                spec.offset_y_pct = cfg.title_offset_y_pct;
                spec.scale = cfg.title_scale;
                spec.box_opacity = cfg.title_box_opacity;
                spec.accent_theme = cfg.title_accent_theme;
                spec.safe_margin = cfg.title_safe_margin;
                burn_title_overlay_rgba(final_frame, spec, t_alpha);
            }

            float master_vid_gain = 1.0F;
            if (cfg.master_fade_in_sec > 0.01F && frame_t_sec < static_cast<double>(cfg.master_fade_in_sec)) {
                master_vid_gain *= std::clamp(
                    static_cast<float>(frame_t_sec / static_cast<double>(cfg.master_fade_in_sec)), 0.0F, 1.0F);
            }
            if (cfg.master_fade_out_sec > 0.01F &&
                (seq_dur_sec - frame_t_sec) < static_cast<double>(cfg.master_fade_out_sec)) {
                master_vid_gain *= std::clamp(
                    static_cast<float>((seq_dur_sec - frame_t_sec) / static_cast<double>(cfg.master_fade_out_sec)),
                    0.0F, 1.0F);
            }
            if (master_vid_gain < 0.999F && final_frame.valid()) {
                const std::size_t px_n =
                    static_cast<std::size_t>(final_frame.width) * static_cast<std::size_t>(final_frame.height);
                for (std::size_t p = 0; p < px_n; ++p) {
                    final_frame.pixels[p * 4ULL + 0] = static_cast<std::uint8_t>(
                        std::lround(static_cast<float>(final_frame.pixels[p * 4ULL + 0]) * master_vid_gain));
                    final_frame.pixels[p * 4ULL + 1] = static_cast<std::uint8_t>(
                        std::lround(static_cast<float>(final_frame.pixels[p * 4ULL + 1]) * master_vid_gain));
                    final_frame.pixels[p * 4ULL + 2] = static_cast<std::uint8_t>(
                        std::lround(static_cast<float>(final_frame.pixels[p * 4ULL + 2]) * master_vid_gain));
                }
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
                if (mux_audio) {
                    const std::uint64_t sample_start = (f * 48000ULL) / static_cast<std::uint64_t>(fps);
                    const std::uint64_t sample_end = ((f + 1ULL) * 48000ULL) / static_cast<std::uint64_t>(fps);
                    mix_audio_slice(
                        audio_spans,
                        audio_cursor_idx,
                        sample_start,
                        sample_end,
                        effective_master_gain,
                        seq_dur_sec,
                        cfg.master_fade_in_sec,
                        cfg.master_fade_out_sec,
                        audio_slice_pcm);
                    if (!audio_slice_pcm.empty()) {
                        (void)mp4_writer.push_audio_pcm(audio_slice_pcm.data(), audio_slice_pcm.size() / 2ULL, false);
                    }
                }
            } else {
                char fname[64]{};
                std::snprintf(fname, sizeof(fname), "frame_%06llu.png", static_cast<unsigned long long>(f + 1));
                if (!write_png_rgba(final_frame, output_path / fname, &err)) {
                    write_ok = false;
                    break;
                }
            }

            if (mux_audio && audio_cursor_idx > 0U && audio_cursor_idx <= audio_spans.size()) {
                for (std::size_t done_i = 0; done_i < audio_cursor_idx; ++done_i) {
                    if (!audio_spans[done_i].pcm_48k_stereo.empty()) {
                        std::vector<std::int16_t>{}.swap(audio_spans[done_i].pcm_48k_stereo);
                    }
                }
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                progress_.current_frame = f + 1;
                progress_.message =
                    "Rendering frame " + std::to_string(f + 1) + " / " + std::to_string(total_frames);
            }

            const int yield_ms = yield_ms_.load(std::memory_order_relaxed);
            if (yield_ms > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(yield_ms));
            }
        }

        if (cfg.format == ExportFormat::mp4_h264_mf) {
            std::uint64_t final_bytes = 0;
            std::string stop_err;
            if (!mp4_writer.stop(&final_bytes, &stop_err) && write_ok) {
                write_ok = false;
                err = stop_err;
            }
            if (cancelled) {
                std::error_code ec;
                std::filesystem::remove(output_path, ec);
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
