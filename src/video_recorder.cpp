#include "skyrim_cinema/video_recorder.h"
#include "skyrim_cinema/video_compositor.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

using Microsoft::WRL::ComPtr;

namespace skyrim_cinema {
namespace {
[[nodiscard]] std::string format_hr(HRESULT hr) {
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned int>(hr));
  return std::string{buf};
}

[[nodiscard]] bool
configure_aac_audio_stream(const ComPtr<IMFSinkWriter> &writer,
                           std::uint32_t audio_bitrate_bps,
                           DWORD &out_audio_stream_idx) {
  ComPtr<IMFMediaType> aac_type;
  if (FAILED(MFCreateMediaType(&aac_type)) || !aac_type) {
    return false;
  }
  const std::uint32_t clamped_bps =
      (audio_bitrate_bps <= 96'000U)
          ? 96'000U
          : ((audio_bitrate_bps <= 128'000U)
                 ? 128'000U
                 : ((audio_bitrate_bps <= 160'000U) ? 160'000U : 192'000U));
  aac_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
  aac_type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
  aac_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16U);
  aac_type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000U);
  aac_type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2U);
  aac_type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, clamped_bps / 8U);
  aac_type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0U);

  DWORD audio_idx = 0;
  if (FAILED(writer->AddStream(aac_type.Get(), &audio_idx))) {
    return false;
  }

  ComPtr<IMFMediaType> pcm_in;
  if (FAILED(MFCreateMediaType(&pcm_in)) || !pcm_in) {
    return false;
  }
  pcm_in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
  pcm_in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
  pcm_in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16U);
  pcm_in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000U);
  pcm_in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2U);
  pcm_in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4U);
  pcm_in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000U);

  if (FAILED(writer->SetInputMediaType(audio_idx, pcm_in.Get(), nullptr))) {
    return false;
  }
  out_audio_stream_idx = audio_idx;
  return true;
}

[[nodiscard]] bool
create_h264_sink_writer(const std::filesystem::path &mp4_path,
                        const VideoRecorderConfig &cfg, bool enable_hardware,
                        ComPtr<IMFSinkWriter> &out_writer,
                        DWORD &out_stream_idx, bool &out_audio_ready,
                        DWORD &out_audio_stream_idx, std::string &out_error) {
  out_audio_ready = false;
  out_audio_stream_idx = 0;

  ComPtr<IMFAttributes> attrs;
  HRESULT hr = MFCreateAttributes(&attrs, 2);
  if (FAILED(hr)) {
    out_error = "MFCreateAttributes failed: " + format_hr(hr);
    return false;
  }
  attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,
                   enable_hardware ? TRUE : FALSE);
  attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);

  ComPtr<IMFSinkWriter> writer;
  hr = MFCreateSinkWriterFromURL(mp4_path.c_str(), nullptr, attrs.Get(),
                                 &writer);
  if (FAILED(hr) || !writer) {
    out_error = "MFCreateSinkWriterFromURL failed: " + format_hr(hr);
    return false;
  }

  ComPtr<IMFMediaType> out_type;
  hr = MFCreateMediaType(&out_type);
  if (FAILED(hr)) {
    out_error = "MFCreateMediaType (output) failed: " + format_hr(hr);
    return false;
  }
  out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
  out_type->SetUINT32(MF_MT_AVG_BITRATE, cfg.bitrate_bps);
  out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  MFSetAttributeSize(out_type.Get(), MF_MT_FRAME_SIZE,
                     static_cast<UINT32>(cfg.target_width),
                     static_cast<UINT32>(cfg.target_height));
  MFSetAttributeRatio(out_type.Get(), MF_MT_FRAME_RATE,
                      static_cast<UINT32>(cfg.fps), 1);
  MFSetAttributeRatio(out_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

  DWORD stream_idx = 0;
  hr = writer->AddStream(out_type.Get(), &stream_idx);
  if (FAILED(hr)) {
    out_error = "IMFSinkWriter::AddStream(H264) failed: " + format_hr(hr);
    return false;
  }

  ComPtr<IMFMediaType> in_type;
  hr = MFCreateMediaType(&in_type);
  if (FAILED(hr)) {
    out_error = "MFCreateMediaType (input) failed: " + format_hr(hr);
    return false;
  }
  in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  in_type->SetUINT32(MF_MT_DEFAULT_STRIDE,
                     static_cast<UINT32>(cfg.target_width * 4));
  MFSetAttributeSize(in_type.Get(), MF_MT_FRAME_SIZE,
                     static_cast<UINT32>(cfg.target_width),
                     static_cast<UINT32>(cfg.target_height));
  MFSetAttributeRatio(in_type.Get(), MF_MT_FRAME_RATE,
                      static_cast<UINT32>(cfg.fps), 1);
  MFSetAttributeRatio(in_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

  hr = writer->SetInputMediaType(stream_idx, in_type.Get(), nullptr);
  if (FAILED(hr)) {
    out_error =
        "IMFSinkWriter::SetInputMediaType(RGB32) failed: " + format_hr(hr);
    return false;
  }

  if (cfg.enable_audio) {
    if (configure_aac_audio_stream(writer, cfg.audio_bitrate_bps,
                                   out_audio_stream_idx)) {
      out_audio_ready = true;
    } else {
      // Release exclusive handle before retrying cleanly as video-only.
      writer.Reset();
      ComPtr<IMFSinkWriter> fallback_writer;
      DWORD fb_stream_idx = 0;
      bool fb_audio = false;
      DWORD fb_audio_idx = 0;
      VideoRecorderConfig video_only = cfg;
      video_only.enable_audio = false;
      if (create_h264_sink_writer(mp4_path, video_only, enable_hardware,
                                  fallback_writer, fb_stream_idx, fb_audio,
                                  fb_audio_idx, out_error)) {
        out_writer = std::move(fallback_writer);
        out_stream_idx = fb_stream_idx;
        out_audio_ready = false;
        out_audio_stream_idx = 0;
        return true;
      }
      return false;
    }
  }

  hr = writer->BeginWriting();
  if (FAILED(hr)) {
    out_error = "IMFSinkWriter::BeginWriting failed: " + format_hr(hr);
    return false;
  }

  out_writer = std::move(writer);
  out_stream_idx = stream_idx;
  return true;
}
} // namespace

VideoRecorder::~VideoRecorder() {
  (void)stop();
  release_staging_textures();
}

bool VideoRecorder::start(const std::filesystem::path &mp4_path,
                          const VideoRecorderConfig &cfg,
                          std::string *out_error) {
  (void)stop();
  release_staging_textures();

  if (mp4_path.has_parent_path()) {
    std::error_code ec;
    std::filesystem::create_directories(mp4_path.parent_path(), ec);
    if (ec) {
      if (out_error) {
        *out_error = "Cannot create destination folder for MP4 recording.";
      }
      return false;
    }
  }

  VideoRecorderConfig sanitized = cfg;
  sanitized.target_width = std::clamp(sanitized.target_width, 64, 3840) & ~1;
  sanitized.target_height = std::clamp(sanitized.target_height, 64, 2160) & ~1;
  sanitized.fps =
      (sanitized.fps == 24 || sanitized.fps == 60) ? sanitized.fps : 30;
  sanitized.bitrate_bps =
      std::clamp<std::uint32_t>(sanitized.bitrate_bps, 1'000'000U, 60'000'000U);

  {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = sanitized;
    mp4_path_ = mp4_path;
    queue_.clear();
    audio_queue_.clear();
    free_frame_buffers_.clear();
    worker_init_done_ = false;
    worker_init_ok_ = false;
    audio_stream_ready_ = false;
    stop_requested_ = false;
    active_.store(true, std::memory_order_release);
    frames_encoded_ = 0;
    frames_dropped_ = 0;
    audio_frames_queued_ = 0;
    audio_frames_encoded_ = 0;
    bytes_on_disk_ = 0;
    first_pts_us_ = -1;
    last_pts_us_ = -1;
    last_captured_pts_us_ = -1;
    last_error_.clear();
  }

  worker_ = std::thread(&VideoRecorder::worker_main, this, mp4_path);

  {
    std::unique_lock<std::mutex> lock(mutex_);
    init_cv_.wait(lock, [this]() { return worker_init_done_; });
    if (!worker_init_ok_) {
      if (out_error) {
        *out_error = last_error_;
      }
      active_.store(false, std::memory_order_release);
      lock.unlock();
      if (worker_.joinable()) {
        worker_.join();
      }
      return false;
    }
  }

  return true;
}

void VideoRecorder::worker_main(std::filesystem::path mp4_path) {
  const HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_init = (chr == S_OK || chr == S_FALSE);
  const bool mf_init = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));

  ComPtr<IMFSinkWriter> writer;
  DWORD stream_idx = 0;
  bool audio_ready = false;
  DWORD audio_stream_idx = 0;
  std::string init_err;

  bool hw_active = false;
  if (!mf_init) {
    init_err = "MFStartup failed.";
  } else {
    if (create_h264_sink_writer(mp4_path, config_, true, writer, stream_idx,
                                audio_ready, audio_stream_idx, init_err)) {
      hw_active = true;
    } else {
      std::string sw_err;
      if (!create_h264_sink_writer(mp4_path, config_, false, writer,
                                   stream_idx, audio_ready,
                                   audio_stream_idx, sw_err)) {
        init_err += " | Software fallback failed: " + sw_err;
      }
    }
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    worker_init_done_ = true;
    worker_init_ok_ = (writer != nullptr);
    audio_stream_ready_ = audio_ready;
    hardware_encoder_active_ = (writer != nullptr) && hw_active;
    if (!worker_init_ok_) {
      last_error_ = init_err;
    }
  }
      init_cv_.notify_all();

      if (!writer) {
        if (mf_init) {
          MFShutdown();
        }
        if (com_init) {
          CoUninitialize();
        }
        return;
      }

      const LONGLONG default_dur_hns =
          10'000'000LL / static_cast<LONGLONG>(std::max(1, config_.fps));
      const DWORD frame_bytes =
          static_cast<DWORD>(config_.target_width * config_.target_height * 4);
      LONGLONG last_written_hns = -1;

      for (;;) {
        QueuedFrame video_item;
        QueuedAudio audio_item;
        bool write_video = false;
        bool write_audio = false;

        {
          std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this, audio_ready]() {
              return stop_requested_ || !queue_.empty() ||
                     (audio_ready && !audio_queue_.empty());
            });
            const bool have_video = !queue_.empty();
            const bool have_audio = (audio_ready && !audio_queue_.empty());
            if (!have_video && !have_audio && stop_requested_) {
              break;
            }
            if (have_video && have_audio) {
              const LONGLONG v_hns =
                  static_cast<LONGLONG>(queue_.front().pts_us) * 10LL;
              if (v_hns <= audio_queue_.front().pts_hns) {
                write_video = true;
              } else {
                write_audio = true;
              }
            } else if (have_video) {
              write_video = true;
            } else if (have_audio) {
              write_audio = true;
            }

            if (write_video) {
              video_item = std::move(queue_.front());
              queue_.pop_front();
            } else if (write_audio) {
              audio_item = std::move(audio_queue_.front());
              audio_queue_.pop_front();
            }
          }
          if (write_video || write_audio) {
            cv_space_.notify_all();
          }

            if (write_audio) {
              const DWORD audio_bytes = static_cast<DWORD>(
                  audio_item.pcm.size() * sizeof(std::int16_t));
              if (audio_bytes > 0U) {
                ComPtr<IMFMediaBuffer> abuf;
                if (SUCCEEDED(MFCreateMemoryBuffer(audio_bytes, &abuf)) &&
                    abuf) {
                  BYTE *dst = nullptr;
                  if (SUCCEEDED(abuf->Lock(&dst, nullptr, nullptr)) &&
                      dst != nullptr) {
                    std::memcpy(dst, audio_item.pcm.data(), audio_bytes);
                    abuf->Unlock();
                    abuf->SetCurrentLength(audio_bytes);

                    ComPtr<IMFSample> asample;
                    if (SUCCEEDED(MFCreateSample(&asample)) && asample) {
                      asample->AddBuffer(abuf.Get());
                      asample->SetSampleTime(audio_item.pts_hns);
                      asample->SetSampleDuration(
                          std::max<LONGLONG>(1LL, audio_item.dur_hns));
                      const HRESULT aw_hr =
                          writer->WriteSample(audio_stream_idx, asample.Get());
                      if (SUCCEEDED(aw_hr)) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        audio_frames_encoded_ += audio_item.frame_count;
                      } else {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (last_error_.empty()) {
                          last_error_ =
                              "Audio WriteSample failed: " + format_hr(aw_hr);
                        }
                      }
                    }
                  }
                }
              }
              continue;
            }

            if (!write_video || video_item.bgra32.size() < frame_bytes) {
              if (write_video && !video_item.bgra32.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (free_frame_buffers_.size() < 6U) {
                  free_frame_buffers_.push_back(std::move(video_item.bgra32));
                }
              }
              continue;
            }

            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(MFCreateMemoryBuffer(frame_bytes, &buf)) || !buf) {
              std::lock_guard<std::mutex> lock(mutex_);
              if (free_frame_buffers_.size() < 6U) {
                free_frame_buffers_.push_back(std::move(video_item.bgra32));
              }
              continue;
            }
            BYTE *dst = nullptr;
            if (SUCCEEDED(buf->Lock(&dst, nullptr, nullptr)) &&
                dst != nullptr) {
              std::memcpy(dst, video_item.bgra32.data(), frame_bytes);
              buf->Unlock();
              buf->SetCurrentLength(frame_bytes);
            } else {
              std::lock_guard<std::mutex> lock(mutex_);
              if (free_frame_buffers_.size() < 6U) {
                free_frame_buffers_.push_back(std::move(video_item.bgra32));
              }
              continue;
            }
            {
              std::lock_guard<std::mutex> lock(mutex_);
              if (free_frame_buffers_.size() < 6U) {
                free_frame_buffers_.push_back(std::move(video_item.bgra32));
              }
            }

            ComPtr<IMFSample> sample;
            if (FAILED(MFCreateSample(&sample)) || !sample) {
              continue;
            }
            sample->AddBuffer(buf.Get());

            LONGLONG pts_hns = static_cast<LONGLONG>(video_item.pts_us) * 10LL;
            if (pts_hns <= last_written_hns) {
              pts_hns = last_written_hns + default_dur_hns;
            }
            const LONGLONG dur_hns =
                (last_written_hns >= 0)
                    ? std::max<LONGLONG>(default_dur_hns / 2,
                                         pts_hns - last_written_hns)
                    : default_dur_hns;
            last_written_hns = pts_hns;

            sample->SetSampleTime(pts_hns);
            sample->SetSampleDuration(dur_hns);

            const HRESULT write_hr =
                writer->WriteSample(stream_idx, sample.Get());
            if (SUCCEEDED(write_hr)) {
              std::uint64_t next_count = 0;
              {
                std::lock_guard<std::mutex> lock(mutex_);
                next_count = ++frames_encoded_;
              }
              if ((next_count % 10ULL) == 0ULL) {
                std::error_code ec;
                if (std::filesystem::exists(mp4_path, ec)) {
                  const auto cur_size = static_cast<std::uint64_t>(
                      std::filesystem::file_size(mp4_path, ec));
                  if (cur_size > 0) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    bytes_on_disk_ = cur_size;
                  }
                }
              }
            } else {
              std::lock_guard<std::mutex> lock(mutex_);
              ++frames_dropped_;
              last_error_ = "WriteSample failed: " + format_hr(write_hr);
            }
          }

          const HRESULT fin_hr = writer->Finalize();
          writer.Reset();

          std::error_code ec;
          const std::uint64_t final_size =
              std::filesystem::exists(mp4_path, ec)
                  ? static_cast<std::uint64_t>(
                        std::filesystem::file_size(mp4_path, ec))
                  : 0ULL;

          {
            std::lock_guard<std::mutex> lock(mutex_);
            bytes_on_disk_ = final_size;
            if (FAILED(fin_hr) && last_error_.empty()) {
              last_error_ = "Finalize failed: " + format_hr(fin_hr);
            }
          }

          if (mf_init) {
            MFShutdown();
          }
          if (com_init) {
            CoUninitialize();
          }
        }

        bool VideoRecorder::push_cpu_frame(
            const std::uint8_t *src_pixels, int src_w, int src_h, int src_pitch,
            bool src_is_bgra, std::int64_t pts_us, bool allow_drop) {
          if (!active_.load(std::memory_order_acquire) || src_pixels == nullptr ||
              src_w <= 0 || src_h <= 0) {
            return false;
          }

          QueuedFrame frame;
          std::size_t dst_bytes = 0;
          int dst_w = 0;
          int dst_h = 0;
          {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!active_.load(std::memory_order_relaxed) || stop_requested_) {
              return false;
            }
            if (allow_drop) {
              if (queue_.size() >= 4) {
                ++frames_dropped_;
                return false;
              }
            } else {
              cv_space_.wait(lock, [this]() {
                return !active_.load(std::memory_order_relaxed) ||
                       stop_requested_ || queue_.size() < 6;
              });
              if (!active_.load(std::memory_order_relaxed) || stop_requested_) {
                return false;
              }
            }
            if (first_pts_us_ < 0) {
              first_pts_us_ = pts_us;
            }
            last_pts_us_ = pts_us;
            frame.pts_us = std::max<std::int64_t>(0, pts_us - first_pts_us_);
            dst_w = config_.target_width;
            dst_h = config_.target_height;
            dst_bytes = static_cast<std::size_t>(dst_w) *
                        static_cast<std::size_t>(dst_h) * 4ULL;
            if (!free_frame_buffers_.empty()) {
              frame.bgra32 = std::move(free_frame_buffers_.back());
              free_frame_buffers_.pop_back();
            }
          }

          if (frame.bgra32.size() != dst_bytes) {
            frame.bgra32.resize(dst_bytes);
          }
          convert_backbuffer_to_bgra32(src_pixels, src_w, src_h, src_pitch,
                                       src_is_bgra, dst_w, dst_h,
                                       frame.bgra32.data());

          {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!active_.load(std::memory_order_relaxed) || stop_requested_) {
              return false;
            }
            queue_.push_back(std::move(frame));
          }
          cv_.notify_one();
          return true;
        }

        bool VideoRecorder::push_audio_pcm(
            const std::int16_t *interleaved_48k_stereo, std::size_t frame_count,
            bool allow_drop) {
          if (!active_.load(std::memory_order_acquire) ||
              interleaved_48k_stereo == nullptr || frame_count == 0) {
            return false;
          }

          constexpr std::size_t kMaxChunkFrames =
              4800ULL; // 100 ms per IMFSample for AAC encoder headroom
          std::size_t offset = 0;
          while (offset < frame_count) {
            const std::size_t take_frames =
                std::min(kMaxChunkFrames, frame_count - offset);
            QueuedAudio chunk;
            chunk.frame_count = take_frames;
            const std::int16_t *src = interleaved_48k_stereo + offset * 2ULL;
            chunk.pcm.assign(src, src + take_frames * 2ULL);

            {
              std::unique_lock<std::mutex> lock(mutex_);
              if (!active_.load(std::memory_order_relaxed) || stop_requested_ ||
                  !audio_stream_ready_) {
                return false;
              }
              if (allow_drop) {
                if (audio_queue_.size() >= 256) {
                  // Advance timeline frame counter on drop so subsequent packets stay aligned.
                  audio_frames_queued_ += take_frames;
                  return false;
                }
              } else {
                cv_space_.wait(lock, [this]() {
                  return !active_.load(std::memory_order_relaxed) ||
                         stop_requested_ || audio_queue_.size() < 256;
                });
                if (!active_.load(std::memory_order_relaxed) ||
                    stop_requested_ || !audio_stream_ready_) {
                  return false;
                }
              }
              chunk.pts_hns = static_cast<LONGLONG>(
                  (audio_frames_queued_ * 10'000'000ULL) / 48000ULL);
              chunk.dur_hns = static_cast<LONGLONG>(
                  (take_frames * 10'000'000ULL) / 48000ULL);
              audio_frames_queued_ += take_frames;
              audio_queue_.push_back(std::move(chunk));
            }
            cv_.notify_one();
            offset += take_frames;
          }
          return true;
        }

        void VideoRecorder::capture_dx11_backbuffer(
            ID3D11Device * device, ID3D11DeviceContext * context,
            IDXGISwapChain * swap_chain, std::int64_t pts_us) {
          if (!active_.load(std::memory_order_acquire) || device == nullptr ||
              context == nullptr || swap_chain == nullptr) {
            return;
          }

          const std::int64_t interval_us =
              1'000'000LL / static_cast<std::int64_t>(std::max(1, config_.fps));
          if (last_captured_pts_us_ >= 0 &&
              (pts_us - last_captured_pts_us_) < interval_us) {
            return;
          }
          last_captured_pts_us_ = pts_us;

          ComPtr<ID3D11Texture2D> backbuffer;
          if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) ||
              !backbuffer) {
            return;
          }

          D3D11_TEXTURE2D_DESC desc{};
          backbuffer->GetDesc(&desc);
          const bool is_bgra = (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                                desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
          const bool is_rgba = (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                                desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
          if (!is_bgra && !is_rgba) {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = "Unsupported swapchain DXGI_FORMAT (" +
                          std::to_string(desc.Format) + ") for capture.";
            return;
          }

          const int target_slots =
              std::clamp(desired_staging_slots_.load(std::memory_order_relaxed),
                         2, 3);
          const int bw = static_cast<int>(desc.Width);
          const int bh = static_cast<int>(desc.Height);
          if (staging_[0] == nullptr || staging_slot_count_ != target_slots ||
              staging_width_ != bw || staging_height_ != bh ||
              staging_format_ != static_cast<int>(desc.Format)) {
            release_staging_textures();
            D3D11_TEXTURE2D_DESC st_desc{};
            st_desc.Width = desc.Width;
            st_desc.Height = desc.Height;
            st_desc.MipLevels = 1;
            st_desc.ArraySize = 1;
            st_desc.Format = desc.Format;
            st_desc.SampleDesc.Count = 1;
            st_desc.Usage = D3D11_USAGE_STAGING;
            st_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for (int i = 0; i < target_slots; ++i) {
              if (FAILED(device->CreateTexture2D(&st_desc, nullptr,
                                                 &staging_[i]))) {
                release_staging_textures();
                return;
              }
              staging_occupied_[i] = false;
            }
            staging_slot_count_ = target_slots;
            staging_width_ = bw;
            staging_height_ = bh;
            staging_format_ = static_cast<int>(desc.Format);
            staging_write_idx_ = 0;
          }

          const int slots = std::clamp(staging_slot_count_, 2, 3);
          const int w_slot = staging_write_idx_ % slots;
          const int r_slot = (staging_write_idx_ + 1) % slots;
          staging_write_idx_ = (staging_write_idx_ + 1) % slots;

          context->CopyResource(staging_[w_slot], backbuffer.Get());
          staging_pts_[w_slot] = pts_us;
          staging_occupied_[w_slot] = true;

          if (staging_occupied_[r_slot] && staging_[r_slot] != nullptr) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT map_hr =
                context->Map(staging_[r_slot], 0, D3D11_MAP_READ,
                             D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
            if (SUCCEEDED(map_hr) && mapped.pData != nullptr) {
              (void)push_cpu_frame(
                  static_cast<const std::uint8_t *>(mapped.pData), bw, bh,
                  static_cast<int>(mapped.RowPitch), is_bgra,
                  staging_pts_[r_slot], true);
              context->Unmap(staging_[r_slot], 0);
              staging_occupied_[r_slot] = false;
            }
          }
        }

        void VideoRecorder::release_staging_textures() noexcept {
          for (int i = 0; i < 3; ++i) {
            if (staging_[i] != nullptr) {
              staging_[i]->Release();
              staging_[i] = nullptr;
            }
            staging_occupied_[i] = false;
            staging_pts_[i] = -1;
          }
          staging_slot_count_ = 0;
          staging_width_ = 0;
          staging_height_ = 0;
          staging_format_ = 0;
          staging_write_idx_ = 0;
        }

        void VideoRecorder::set_desired_staging_slots(int slots) noexcept {
          desired_staging_slots_.store(std::clamp(slots, 2, 3),
                                       std::memory_order_relaxed);
        }

        void VideoRecorder::on_resize_buffers() noexcept {
          release_staging_textures();
        }

        bool VideoRecorder::stop(std::uint64_t *out_file_bytes,
                                 std::string *out_error) {
          {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!active_.load(std::memory_order_relaxed) && !worker_.joinable()) {
              return true;
            }
            stop_requested_ = true;
            active_.store(false, std::memory_order_release);
          }
          cv_.notify_all();
          cv_space_.notify_all();
          if (worker_.joinable()) {
            worker_.join();
          }
          release_staging_textures();

          std::lock_guard<std::mutex> lock(mutex_);
          free_frame_buffers_.clear();
          if (out_file_bytes) {
            *out_file_bytes = bytes_on_disk_;
          }
          if (out_error) {
            *out_error = last_error_;
          }
          return last_error_.empty();
        }

        VideoRecorderStats VideoRecorder::stats() const {
          std::lock_guard<std::mutex> lock(mutex_);
          VideoRecorderStats s;
          s.active = active_.load(std::memory_order_relaxed);
          s.audio_enabled = audio_stream_ready_;
          s.hardware_h264_active = hardware_encoder_active_;
          s.queue_depth = queue_.size();
          s.frames_encoded = frames_encoded_;
          s.frames_dropped = frames_dropped_;
          s.audio_frames_encoded = audio_frames_encoded_;
          s.bytes_on_disk = bytes_on_disk_;
          if (first_pts_us_ >= 0 && last_pts_us_ >= first_pts_us_) {
            s.encoded_seconds =
                static_cast<double>(last_pts_us_ - first_pts_us_) / 1'000'000.0;
          }
          s.last_error = last_error_;
          return s;
        }
      } // namespace skyrim_cinema
