#include "skyrim_cinema/video_player.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <system_error>

using Microsoft::WRL::ComPtr;

namespace skyrim_cinema
{
    namespace
    {
        struct ReaderSlot
        {
            std::filesystem::path path;
            ComPtr<IMFSourceReader> reader;
            int src_w{0};
            int src_h{0};
            std::int32_t stride{0};
            Timestamp last_pts{-std::chrono::seconds{1000}};
            RgbaFrame last_frame;

            void reset() noexcept
            {
                reader.Reset();
                path.clear();
                src_w = 0;
                src_h = 0;
                stride = 0;
                last_pts = Timestamp{-std::chrono::seconds{1000}};
                last_frame = RgbaFrame{};
            }

            bool open(const std::filesystem::path& file_path)
            {
                if (reader && path == file_path) {
                    return true;
                }
                reset();

                std::error_code ec;
                if (file_path.empty() || !std::filesystem::exists(file_path, ec)) {
                    return false;
                }

                ComPtr<IMFAttributes> attrs;
                if (SUCCEEDED(MFCreateAttributes(&attrs, 1))) {
                    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
                }
                if (FAILED(MFCreateSourceReaderFromURL(file_path.c_str(), attrs.Get(), &reader)) || !reader) {
                    reset();
                    return false;
                }

                ComPtr<IMFMediaType> req_type;
                if (FAILED(MFCreateMediaType(&req_type)) || !req_type) {
                    reset();
                    return false;
                }
                req_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                req_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                if (FAILED(reader->SetCurrentMediaType(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, req_type.Get()))) {
                    reset();
                    return false;
                }

                ComPtr<IMFMediaType> cur_type;
                if (FAILED(reader->GetCurrentMediaType(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &cur_type)) ||
                    !cur_type) {
                    reset();
                    return false;
                }

                UINT32 w = 0;
                UINT32 h = 0;
                if (FAILED(MFGetAttributeSize(cur_type.Get(), MF_MT_FRAME_SIZE, &w, &h)) ||
                    w < 16 || h < 16 || w > 16384 || h > 16384) {
                    reset();
                    return false;
                }
                src_w = static_cast<int>(w);
                src_h = static_cast<int>(h);

                UINT32 raw_stride = 0;
                if (SUCCEEDED(cur_type->GetUINT32(MF_MT_DEFAULT_STRIDE, &raw_stride))) {
                    stride = static_cast<std::int32_t>(raw_stride);
                } else {
                    stride = src_w * 4;
                }

                path = file_path;
                return true;
            }

            bool decode_at(const std::filesystem::path& file_path, Timestamp target_time, int max_w, int max_h, RgbaFrame& out)
            {
                std::string ext = file_path.extension().string();
                for (char& ch : ext) {
                    if (ch >= 'A' && ch <= 'Z') {
                        ch = static_cast<char>(ch - 'A' + 'a');
                    }
                }
                if (ext == ".png") {
                    if (path == file_path && last_frame.valid() &&
                        last_frame.width <= max_w && last_frame.height <= max_h) {
                        out = last_frame;
                        return true;
                    }
                    reset();
                    if (!read_png_rgba(file_path, max_w, max_h, last_frame)) {
                        return false;
                    }
                    path = file_path;
                    src_w = last_frame.width;
                    src_h = last_frame.height;
                    stride = src_w * 4;
                    last_pts = Timestamp::zero();
                    out = last_frame;
                    return true;
                }

                if (!open(file_path)) {
                    return false;
                }

                const Timestamp clamped_target = std::max(Timestamp::zero(), target_time);
                const std::int64_t delta_us = (clamped_target - last_pts).count();

                // Fast reuse if target sits within half a 60fps frame of the cached decoded frame.
                if (last_frame.valid() && std::abs(delta_us) <= 12'000LL) {
                    out = last_frame;
                    return true;
                }

                const bool need_seek = (delta_us < 0) || (delta_us > 450'000LL) || !last_frame.valid();
                if (need_seek) {
                    PROPVARIANT seek_var{};
                    PropVariantInit(&seek_var);
                    seek_var.vt = VT_I8;
                    seek_var.hVal.QuadPart = static_cast<LONGLONG>(clamped_target.count()) * 10LL;
                    const HRESULT shr = reader->SetCurrentPosition(GUID_NULL, seek_var);
                    PropVariantClear(&seek_var);
                    if (FAILED(shr)) {
                        return false;
                    }
                    last_frame = RgbaFrame{};
                    last_pts = Timestamp{-std::chrono::seconds{1000}};
                }

                int dst_w = src_w;
                int dst_h = src_h;
                if (dst_w > max_w || dst_h > max_h) {
                    const double scale = std::min(
                        static_cast<double>(max_w) / static_cast<double>(dst_w),
                        static_cast<double>(max_h) / static_cast<double>(dst_h));
                    dst_w = std::max(16, static_cast<int>(std::llround(static_cast<double>(dst_w) * scale)) & ~1);
                    dst_h = std::max(16, static_cast<int>(std::llround(static_cast<double>(dst_h) * scale)) & ~1);
                }

                bool got_any = false;
                for (int iter = 0; iter < 60; ++iter) {
                    DWORD stream_idx = 0;
                    DWORD flags = 0;
                    LONGLONG sample_hns = 0;
                    ComPtr<IMFSample> sample;
                    const HRESULT rhr = reader->ReadSample(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                        0,
                        &stream_idx,
                        &flags,
                        &sample_hns,
                        &sample);
                    if (FAILED(rhr)) {
                        break;
                    }
                    if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
                        ComPtr<IMFMediaType> cur_type;
                        if (SUCCEEDED(reader->GetCurrentMediaType(
                                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &cur_type)) &&
                            cur_type) {
                            UINT32 w = 0;
                            UINT32 h = 0;
                            if (SUCCEEDED(MFGetAttributeSize(cur_type.Get(), MF_MT_FRAME_SIZE, &w, &h)) &&
                                w >= 16 && h >= 16 && w <= 16384 && h <= 16384) {
                                src_w = static_cast<int>(w);
                                src_h = static_cast<int>(h);
                            }
                            UINT32 rs = 0;
                            if (SUCCEEDED(cur_type->GetUINT32(MF_MT_DEFAULT_STRIDE, &rs))) {
                                stride = static_cast<std::int32_t>(rs);
                            }
                        }
                    }
                    if (sample) {
                        ComPtr<IMFMediaBuffer> buf;
                        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                            BYTE* ptr = nullptr;
                            DWORD max_len = 0;
                            DWORD cur_len = 0;
                            if (SUCCEEDED(buf->Lock(&ptr, &max_len, &cur_len)) && ptr != nullptr &&
                                src_w >= 16 && src_h >= 16 && src_w <= 16384 && src_h <= 16384) {
                                const std::uint64_t row_abs = static_cast<std::uint64_t>(
                                    std::max<std::int64_t>(
                                        static_cast<std::int64_t>(src_w) * 4LL,
                                        std::llabs(static_cast<std::int64_t>(stride))));
                                const std::uint64_t needed64 = row_abs * static_cast<std::uint64_t>(src_h);
                                if (static_cast<std::uint64_t>(cur_len) >= needed64) {
                                    convert_bgra32_to_rgba32(ptr, src_w, src_h, stride, dst_w, dst_h, last_frame);
                                    last_pts = Timestamp{sample_hns / 10LL};
                                    got_any = true;
                                }
                                buf->Unlock();
                            }
                        }
                    }
                    if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                        break;
                    }
                    if (got_any && last_pts + Timestamp{std::chrono::milliseconds{10}} >= clamped_target) {
                        break;
                    }
                }

                if (last_frame.valid()) {
                    out = last_frame;
                    return true;
                }
                return false;
            }
        };

        [[nodiscard]] bool requests_close_enough(const PreviewFrameRequest& a, const PreviewFrameRequest& b)
        {
            return a.primary_mp4 == b.primary_mp4 &&
                   a.partner_mp4 == b.partner_mp4 &&
                   std::abs(a.primary_u0 - b.primary_u0) < 0.002F &&
                   std::abs(a.primary_v0 - b.primary_v0) < 0.002F &&
                   std::abs(a.primary_u1 - b.primary_u1) < 0.002F &&
                   std::abs(a.primary_v1 - b.primary_v1) < 0.002F &&
                   std::abs(a.partner_u0 - b.partner_u0) < 0.002F &&
                   std::abs(a.partner_v0 - b.partner_v0) < 0.002F &&
                   std::abs(a.partner_u1 - b.partner_u1) < 0.002F &&
                   std::abs(a.partner_v1 - b.partner_v1) < 0.002F &&
                   a.transition == b.transition &&
                   a.transition_is_outgoing == b.transition_is_outgoing &&
                   std::abs(a.transition_progress - b.transition_progress) < 0.01F &&
                   std::abs(a.opacity - b.opacity) < 0.01F &&
                   std::abs((a.primary_time - b.primary_time).count()) <= 15'000LL &&
                   std::abs((a.partner_time - b.partner_time).count()) <= 15'000LL;
        }
    } // namespace

    struct Mp4FrameCache::Impl
    {
        bool com_init{false};
        bool mf_init{false};
        ReaderSlot slot{};

        Impl() noexcept
        {
            const HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            com_init = (chr == S_OK || chr == S_FALSE);
            mf_init = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));
        }

        ~Impl()
        {
            slot.reset();
            if (mf_init) {
                MFShutdown();
            }
            if (com_init) {
                CoUninitialize();
            }
        }
    };

    Mp4FrameCache::Mp4FrameCache()
        : impl_(std::make_unique<Impl>())
    {
    }

    Mp4FrameCache::~Mp4FrameCache() = default;

    bool Mp4FrameCache::decode_at(
        const std::filesystem::path& mp4_path,
        Timestamp time,
        int max_w,
        int max_h,
        RgbaFrame& out_frame) noexcept
    {
        if (!impl_ || !impl_->mf_init) {
            return false;
        }
        return impl_->slot.decode_at(mp4_path, time, max_w, max_h, out_frame);
    }

    void Mp4FrameCache::clear() noexcept
    {
        if (impl_) {
            impl_->slot.reset();
        }
    }

    bool decode_mp4_frame_at(
        const std::filesystem::path& mp4_path,
        Timestamp time,
        int max_w,
        int max_h,
        RgbaFrame& out_frame,
        std::string* out_error) noexcept
    {
        Mp4FrameCache cache;
        const bool ok = cache.decode_at(mp4_path, time, max_w, max_h, out_frame);
        if (!ok && out_error) {
            *out_error = "Failed decoding video frame from " + mp4_path.filename().string();
        }
        return ok;
    }

    VideoPlayer::VideoPlayer()
    {
        worker_ = std::thread(&VideoPlayer::worker_main, this);
    }

    VideoPlayer::~VideoPlayer()
    {
        shutdown();
    }

    void VideoPlayer::shutdown() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (shutdown_) {
                release_dx11_resources();
                return;
            }
            shutdown_ = true;
        }
        cv_.notify_all();
        invalidate_cv_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
        release_dx11_resources();
    }

    void VideoPlayer::set_max_preview_size(int max_w, int max_h) noexcept
    {
        max_preview_w_.store(std::clamp(max_w, 320, 960), std::memory_order_relaxed);
        max_preview_h_.store(std::clamp(max_h, 180, 540), std::memory_order_relaxed);
    }

    void VideoPlayer::request_frame(const PreviewFrameRequest& req)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (has_last_dispatched_ && requests_close_enough(req, last_dispatched_)) {
            return;
        }
        pending_req_ = req;
        last_dispatched_ = req;
        has_last_dispatched_ = true;
        request_pending_ = true;
        cv_.notify_one();
    }

    void VideoPlayer::invalidate_file(const std::filesystem::path& path)
    {
        if (path.empty()) {
            return;
        }
        std::unique_lock<std::mutex> lock(mutex_);
        if (shutdown_) {
            return;
        }
        invalidate_queue_.push_back(path);
        has_last_dispatched_ = false;
        if (request_pending_ &&
            (pending_req_.primary_mp4 == path || pending_req_.partner_mp4 == path)) {
            request_pending_ = false;
        }
        const std::uint64_t target_gen = ++invalidate_generation_;
        cv_.notify_one();
        invalidate_cv_.wait_for(lock, std::chrono::seconds{2}, [this, target_gen]() {
            return shutdown_ || invalidate_completed_generation_ >= target_gen;
        });
    }

    void VideoPlayer::worker_main()
    {
        const HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool com_init = (chr == S_OK || chr == S_FALSE);
        const bool mf_init = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));

        ReaderSlot primary_slot;
        ReaderSlot partner_slot;

        for (;;) {
            PreviewFrameRequest req;
            bool do_decode = false;
            std::vector<std::filesystem::path> to_invalidate;
            std::uint64_t inv_gen = 0;

            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() {
                    return shutdown_ || !invalidate_queue_.empty() || request_pending_;
                });
                if (shutdown_) {
                    break;
                }
                if (!invalidate_queue_.empty()) {
                    to_invalidate.swap(invalidate_queue_);
                    inv_gen = invalidate_generation_;
                }
                if (request_pending_) {
                    req = pending_req_;
                    request_pending_ = false;
                    do_decode = true;
                }
            }

            if (inv_gen > 0) {
                for (const auto& inv_path : to_invalidate) {
                    if (inv_path.empty()) {
                        continue;
                    }
                    std::error_code ec;
                    const auto inv_canon = std::filesystem::weakly_canonical(inv_path, ec);
                    auto matches = [&](const std::filesystem::path& slot_path) {
                        if (slot_path == inv_path) {
                            return true;
                        }
                        if (!ec && !slot_path.empty()) {
                            std::error_code e2;
                            return std::filesystem::weakly_canonical(slot_path, e2) == inv_canon;
                        }
                        return false;
                    };
                    if (matches(primary_slot.path)) {
                        primary_slot.reset();
                    }
                    if (matches(partner_slot.path)) {
                        partner_slot.reset();
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (!to_invalidate.empty()) {
                        staged_rgba_ = RgbaFrame{};
                        status_text_.clear();
                    }
                    invalidate_completed_generation_ =
                        std::max(invalidate_completed_generation_, inv_gen);
                }
                invalidate_cv_.notify_all();
            }

            if (!do_decode || !mf_init) {
                continue;
            }

            const int cur_max_w = max_preview_w_.load(std::memory_order_relaxed);
            const int cur_max_h = max_preview_h_.load(std::memory_order_relaxed);

            RgbaFrame primary_frame;
            bool primary_ok = false;
            if (!req.primary_mp4.empty()) {
                primary_ok = primary_slot.decode_at(req.primary_mp4, req.primary_time, cur_max_w, cur_max_h, primary_frame);
            } else {
                primary_slot.reset();
            }

            if (!primary_ok) {
                std::lock_guard<std::mutex> lock(mutex_);
                status_text_ = req.primary_mp4.empty()
                                   ? "No MP4 backing file"
                                   : ("Cannot decode: " + req.primary_mp4.filename().string());
                continue;
            }

            RgbaFrame partner_frame;
            const RgbaFrame* partner_ptr = nullptr;
            if (req.primary_u0 > 0.001F || req.primary_v0 > 0.001F ||
                req.primary_u1 < 0.999F || req.primary_v1 < 0.999F) {
                crop_and_scale_rgba_frame(
                    primary_frame,
                    req.primary_u0, req.primary_v0, req.primary_u1, req.primary_v1,
                    primary_frame.width, primary_frame.height,
                    primary_frame);
            }
            if (!req.partner_mp4.empty() &&
                (req.transition == TransitionType::cross_dissolve ||
                 req.transition == TransitionType::wipe_left ||
                 req.transition == TransitionType::wipe_right)) {
                if (partner_slot.decode_at(req.partner_mp4, req.partner_time, cur_max_w, cur_max_h, partner_frame)) {
                    if (req.partner_u0 > 0.001F || req.partner_v0 > 0.001F ||
                        req.partner_u1 < 0.999F || req.partner_v1 < 0.999F) {
                        crop_and_scale_rgba_frame(
                            partner_frame,
                            req.partner_u0, req.partner_v0, req.partner_u1, req.partner_v1,
                            partner_frame.width, partner_frame.height,
                            partner_frame);
                    }
                    partner_ptr = &partner_frame;
                }
            }

            RgbaFrame composited;
            composite_transition_frame(
                primary_frame,
                partner_ptr,
                req.transition,
                req.transition_progress,
                req.transition_is_outgoing,
                req.opacity,
                composited);

            if (composited.valid()) {
                std::lock_guard<std::mutex> lock(mutex_);
                staged_rgba_ = std::move(composited);
                ++staged_generation_;
                status_text_ = std::to_string(primary_slot.src_w) + "x" + std::to_string(primary_slot.src_h);
            }
        }

        primary_slot.reset();
        partner_slot.reset();
        if (mf_init) {
            MFShutdown();
        }
        if (com_init) {
            CoUninitialize();
        }
    }

    void VideoPlayer::upload_to_dx11(ID3D11Device* device, ID3D11DeviceContext* context) noexcept
    {
        try {
            if (device == nullptr || context == nullptr) {
                return;
            }

            RgbaFrame frame_to_upload;
            std::uint64_t gen = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!staged_rgba_.valid()) {
                    has_uploaded_frame_ = false;
                    return;
                }
                if (staged_generation_ == uploaded_generation_) {
                    return;
                }
                frame_to_upload = staged_rgba_;
                gen = staged_generation_;
            }

            if (texture_ == nullptr || srv_ == nullptr ||
                tex_width_ != frame_to_upload.width || tex_height_ != frame_to_upload.height) {
                release_dx11_resources();

                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = static_cast<UINT>(frame_to_upload.width);
                desc.Height = static_cast<UINT>(frame_to_upload.height);
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

                if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture_)) || texture_ == nullptr) {
                    release_dx11_resources();
                    return;
                }
                D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
                srv_desc.Format = desc.Format;
                srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                srv_desc.Texture2D.MipLevels = 1;
                if (FAILED(device->CreateShaderResourceView(texture_, &srv_desc, &srv_)) || srv_ == nullptr) {
                    release_dx11_resources();
                    return;
                }
                tex_width_ = frame_to_upload.width;
                tex_height_ = frame_to_upload.height;
            }

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(context->Map(texture_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) && mapped.pData != nullptr) {
                const std::size_t row_bytes = static_cast<std::size_t>(frame_to_upload.width) * 4ULL;
                for (int y = 0; y < frame_to_upload.height; ++y) {
                    std::memcpy(
                        static_cast<std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                        frame_to_upload.pixels.data() + static_cast<std::size_t>(y) * row_bytes,
                        row_bytes);
                }
                context->Unmap(texture_, 0);
                uploaded_generation_ = gen;
                has_uploaded_frame_ = true;
            }
        } catch (...) {
            release_dx11_resources();
        }
    }

    void VideoPlayer::release_dx11_resources() noexcept
    {
        if (srv_ != nullptr) {
            srv_->Release();
            srv_ = nullptr;
        }
        if (texture_ != nullptr) {
            texture_->Release();
            texture_ = nullptr;
        }
        tex_width_ = 0;
        tex_height_ = 0;
        has_uploaded_frame_ = false;
    }

    bool VideoPlayer::copy_current_frame(RgbaFrame& out_frame) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!staged_rgba_.valid()) {
            return false;
        }
        out_frame = staged_rgba_;
        return true;
    }

    std::string VideoPlayer::status_text() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_text_;
    }
} // namespace skyrim_cinema
