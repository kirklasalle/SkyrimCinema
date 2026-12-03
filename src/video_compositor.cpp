#include "skyrim_cinema/video_compositor.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <system_error>

using Microsoft::WRL::ComPtr;

namespace skyrim_cinema
{
    namespace
    {
        struct ScopedCom
        {
            bool com_init{false};

            ScopedCom() noexcept
            {
                const HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                com_init = (chr == S_OK || chr == S_FALSE);
            }

            ~ScopedCom()
            {
                if (com_init) {
                    CoUninitialize();
                }
            }
        };

        struct ScopedComMf
        {
            bool com_init{false};
            bool mf_init{false};

            ScopedComMf() noexcept
            {
                const HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                com_init = (chr == S_OK || chr == S_FALSE);
                if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
                    mf_init = true;
                }
            }

            ~ScopedComMf()
            {
                if (mf_init) {
                    MFShutdown();
                }
                if (com_init) {
                    CoUninitialize();
                }
            }
        };

        [[nodiscard]] inline std::uint8_t clamp_u8(int v) noexcept
        {
            return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
        }

        [[nodiscard]] inline std::uint8_t lerp_u8(std::uint8_t a, std::uint8_t b, float t) noexcept
        {
            const float f = static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t;
            return clamp_u8(static_cast<int>(std::lround(f)));
        }

        inline void scale_rgba_into(const RgbaFrame& src, int dst_w, int dst_h, RgbaFrame& out)
        {
            if (src.width == dst_w && src.height == dst_h) {
                out = src;
                return;
            }
            out.width = dst_w;
            out.height = dst_h;
            out.pixels.resize(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4ULL);
            for (int y = 0; y < dst_h; ++y) {
                const int sy = std::clamp((y * src.height) / dst_h, 0, src.height - 1);
                const std::uint8_t* srow = src.pixels.data() + static_cast<std::size_t>(sy) * static_cast<std::size_t>(src.width) * 4ULL;
                std::uint8_t* drow = out.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) * 4ULL;
                for (int x = 0; x < dst_w; ++x) {
                    const int sx = std::clamp((x * src.width) / dst_w, 0, src.width - 1);
                    const std::uint8_t* sp = srow + static_cast<std::size_t>(sx) * 4ULL;
                    std::uint8_t* dp = drow + static_cast<std::size_t>(x) * 4ULL;
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = 255;
                }
            }
        }

        [[nodiscard]] bool open_audio_pcm_reader(
            const std::filesystem::path& mp4_path,
            ComPtr<IMFSourceReader>& out_reader) noexcept
        {
            std::error_code ec;
            if (mp4_path.empty() || !std::filesystem::exists(mp4_path, ec) || ec) {
                return false;
            }

            ComPtr<IMFSourceReader> reader;
            if (FAILED(MFCreateSourceReaderFromURL(mp4_path.c_str(), nullptr, &reader)) || !reader) {
                return false;
            }

            (void)reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            if (FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE))) {
                return false;
            }

            ComPtr<IMFMediaType> pcm_type;
            if (FAILED(MFCreateMediaType(&pcm_type)) || !pcm_type) {
                return false;
            }
            pcm_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            pcm_type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            pcm_type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2U);
            pcm_type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000U);
            pcm_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16U);
            pcm_type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4U);
            pcm_type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000U);

            if (FAILED(reader->SetCurrentMediaType(
                    static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, pcm_type.Get()))) {
                return false;
            }

            out_reader = std::move(reader);
            return true;
        }
    } // namespace

    void convert_backbuffer_to_bgra32(
        const std::uint8_t* src_pixels,
        int src_w,
        int src_h,
        int src_pitch,
        bool src_is_bgra,
        int dst_w,
        int dst_h,
        std::uint8_t* dst_bgra) noexcept
    {
        try {
            if (src_pixels == nullptr || dst_bgra == nullptr ||
                src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 || src_pitch < src_w * 4) {
                return;
            }

            const int dst_pitch = dst_w * 4;
            if (src_w == dst_w && src_h == dst_h && src_is_bgra) {
                for (int y = 0; y < dst_h; ++y) {
                    std::memcpy(
                        dst_bgra + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_pitch),
                        src_pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(src_pitch),
                        static_cast<std::size_t>(dst_pitch));
                }
                return;
            }

            std::vector<int> x_map(static_cast<std::size_t>(dst_w));
            for (int x = 0; x < dst_w; ++x) {
                x_map[static_cast<std::size_t>(x)] =
                    std::clamp(static_cast<int>((static_cast<std::int64_t>(x) * src_w) / dst_w), 0, src_w - 1) * 4;
            }

            for (int y = 0; y < dst_h; ++y) {
                const int sy = std::clamp(
                    static_cast<int>((static_cast<std::int64_t>(y) * src_h) / dst_h), 0, src_h - 1);
                const std::uint8_t* srow = src_pixels + static_cast<std::size_t>(sy) * static_cast<std::size_t>(src_pitch);
                std::uint8_t* drow = dst_bgra + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_pitch);

                if (src_is_bgra) {
                    for (int x = 0; x < dst_w; ++x) {
                        const std::uint8_t* sp = srow + x_map[static_cast<std::size_t>(x)];
                        std::uint8_t* dp = drow + static_cast<std::size_t>(x) * 4ULL;
                        dp[0] = sp[0];
                        dp[1] = sp[1];
                        dp[2] = sp[2];
                        dp[3] = 255;
                    }
                } else {
                    for (int x = 0; x < dst_w; ++x) {
                        const std::uint8_t* sp = srow + x_map[static_cast<std::size_t>(x)];
                        std::uint8_t* dp = drow + static_cast<std::size_t>(x) * 4ULL;
                        dp[0] = sp[2]; // R -> B
                        dp[1] = sp[1]; // G -> G
                        dp[2] = sp[0]; // B -> R
                        dp[3] = 255;
                    }
                }
            }
        } catch (...) {
        }
    }

    void convert_bgra32_to_rgba32(
        const std::uint8_t* src_pixels,
        int src_w,
        int src_h,
        std::int32_t src_stride,
        int dst_w,
        int dst_h,
        RgbaFrame& out) noexcept
    {
        try {
            if (src_pixels == nullptr || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
                return;
            }
            const bool bottom_up = (src_stride < 0);
            const int abs_stride = static_cast<int>(std::max<std::int64_t>(
                static_cast<std::int64_t>(src_w) * 4LL,
                std::llabs(static_cast<std::int64_t>(src_stride))));

            out.width = dst_w;
            out.height = dst_h;
            out.pixels.resize(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4ULL);

            std::vector<int> x_map(static_cast<std::size_t>(dst_w));
            for (int x = 0; x < dst_w; ++x) {
                x_map[static_cast<std::size_t>(x)] =
                    std::clamp(static_cast<int>((static_cast<std::int64_t>(x) * src_w) / dst_w), 0, src_w - 1) * 4;
            }

            const int dst_pitch = dst_w * 4;
            for (int y = 0; y < dst_h; ++y) {
                const int mapped_y = std::clamp(
                    static_cast<int>((static_cast<std::int64_t>(y) * src_h) / dst_h), 0, src_h - 1);
                const int sy = bottom_up ? (src_h - 1 - mapped_y) : mapped_y;
                const std::uint8_t* srow = src_pixels + static_cast<std::size_t>(sy) * static_cast<std::size_t>(abs_stride);
                std::uint8_t* drow = out.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_pitch);

                for (int x = 0; x < dst_w; ++x) {
                    const std::uint8_t* sp = srow + x_map[static_cast<std::size_t>(x)];
                    std::uint8_t* dp = drow + static_cast<std::size_t>(x) * 4ULL;
                    dp[0] = sp[2]; // R
                    dp[1] = sp[1]; // G
                    dp[2] = sp[0]; // B
                    dp[3] = 255;
                }
            }
        } catch (...) {
            out = RgbaFrame{};
        }
    }

    void crop_and_scale_rgba_frame(
        const RgbaFrame& src,
        float u0,
        float v0,
        float u1,
        float v1,
        int dst_w,
        int dst_h,
        RgbaFrame& out)
    {
        if (!src.valid() || dst_w <= 0 || dst_h <= 0) {
            out = RgbaFrame{};
            return;
        }
        const float cu0 = std::clamp(u0, 0.0F, 0.99F);
        const float cv0 = std::clamp(v0, 0.0F, 0.99F);
        const float cu1 = std::clamp(u1, cu0 + 0.01F, 1.0F);
        const float cv1 = std::clamp(v1, cv0 + 0.01F, 1.0F);

        if (cu0 <= 0.001F && cv0 <= 0.001F && cu1 >= 0.999F && cv1 >= 0.999F &&
            src.width == dst_w && src.height == dst_h) {
            if (&out != &src) {
                out = src;
            }
            return;
        }

        RgbaFrame dst;
        dst.width = dst_w;
        dst.height = dst_h;
        dst.pixels.resize(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4ULL);

        const float span_u = cu1 - cu0;
        const float span_v = cv1 - cv0;
        const float src_max_x = static_cast<float>(src.width - 1);
        const float src_max_y = static_cast<float>(src.height - 1);

        for (int y = 0; y < dst_h; ++y) {
            const float ny = (dst_h > 1) ? (static_cast<float>(y) / static_cast<float>(dst_h - 1)) : 0.0F;
            const float sy_f = std::clamp((cv0 + ny * span_v) * src_max_y, 0.0F, src_max_y);
            const int y0 = static_cast<int>(sy_f);
            const int y1 = std::min(y0 + 1, src.height - 1);
            const float fy = sy_f - static_cast<float>(y0);

            std::uint8_t* drow = dst.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) * 4ULL;
            const std::uint8_t* srow0 = src.pixels.data() + static_cast<std::size_t>(y0) * static_cast<std::size_t>(src.width) * 4ULL;
            const std::uint8_t* srow1 = src.pixels.data() + static_cast<std::size_t>(y1) * static_cast<std::size_t>(src.width) * 4ULL;

            for (int x = 0; x < dst_w; ++x) {
                const float nx = (dst_w > 1) ? (static_cast<float>(x) / static_cast<float>(dst_w - 1)) : 0.0F;
                const float sx_f = std::clamp((cu0 + nx * span_u) * src_max_x, 0.0F, src_max_x);
                const int x0 = static_cast<int>(sx_f);
                const int x1 = std::min(x0 + 1, src.width - 1);
                const float fx = sx_f - static_cast<float>(x0);

                const std::uint8_t* p00 = srow0 + static_cast<std::size_t>(x0) * 4ULL;
                const std::uint8_t* p10 = srow0 + static_cast<std::size_t>(x1) * 4ULL;
                const std::uint8_t* p01 = srow1 + static_cast<std::size_t>(x0) * 4ULL;
                const std::uint8_t* p11 = srow1 + static_cast<std::size_t>(x1) * 4ULL;

                const float w00 = (1.0F - fx) * (1.0F - fy);
                const float w10 = fx * (1.0F - fy);
                const float w01 = (1.0F - fx) * fy;
                const float w11 = fx * fy;

                std::uint8_t* dp = drow + static_cast<std::size_t>(x) * 4ULL;
                for (int c = 0; c < 4; ++c) {
                    const float val = w00 * static_cast<float>(p00[c]) +
                                      w10 * static_cast<float>(p10[c]) +
                                      w01 * static_cast<float>(p01[c]) +
                                      w11 * static_cast<float>(p11[c]);
                    dp[c] = static_cast<std::uint8_t>(std::clamp(std::lround(val), 0L, 255L));
                }
            }
        }
        out = std::move(dst);
    }

    namespace {
        struct Glyph5x7 {
            char ch;
            std::array<std::uint8_t, 7> rows; // lower 5 bits: bit4=leftmost .. bit0=rightmost
        };

        [[nodiscard]] const std::array<std::uint8_t, 7>& glyph_rows(char raw_ch) noexcept
        {
            static constexpr std::array<std::uint8_t, 7> kBlank = {0, 0, 0, 0, 0, 0, 0};
            static constexpr Glyph5x7 kTable[] = {
                {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
                {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
                {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
                {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
                {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
                {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
                {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
                {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
                {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
                {'J', {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}},
                {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
                {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
                {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
                {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
                {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
                {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
                {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
                {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
                {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
                {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
                {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
                {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
                {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
                {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
                {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
                {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
                {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
                {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
                {'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
                {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
                {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
                {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
                {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
                {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
                {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
                {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
                {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
                {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
                {':', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}},
                {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
                {',', {0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08}},
                {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
                {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
                {'\'', {0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}},
                {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
                {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
                {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
                {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
                {'&', {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}},
                {'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}},
                {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
                {'@', {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E}},
                {'*', {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}},
                {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
                {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
                {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
                {'~', {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}},
                {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
                {'"', {0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}},
                {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}},
                {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
                {';', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x08}},
            };
            const char upper = (raw_ch >= 'a' && raw_ch <= 'z')
                ? static_cast<char>(raw_ch - ('a' - 'A'))
                : raw_ch;
            for (const auto& entry : kTable) {
                if (entry.ch == upper) {
                    return entry.rows;
                }
            }
            return kBlank;
        }
    } // namespace

    void burn_title_overlay_rgba(
        RgbaFrame& frame,
        const TitleOverlaySpec& spec,
        float alpha)
    {
        if (!frame.valid() || spec.headline.empty()) {
            return;
        }
        const float clamped_alpha = std::clamp(alpha, 0.0F, 1.0F);
        if (clamped_alpha <= 0.005F) {
            return;
        }

        const float scale_mul = std::isfinite(spec.scale) ? std::clamp(spec.scale, 0.6F, 2.0F) : 1.0F;
        const float raw_scale = (static_cast<float>(frame.height) / 240.0F) * scale_mul;
        const int scale = std::clamp(static_cast<int>(std::lround(raw_scale)), 1, 10);
        const int sub_scale = std::max(1, (scale * 2) / 3);
        const int glyph_h = 7 * scale;
        const int char_adv = 6 * scale;
        const bool has_sub = !spec.subtitle.empty();
        const int sub_glyph_h = has_sub ? (7 * sub_scale) : 0;
        const int sub_char_adv = 6 * sub_scale;
        const int line_gap = has_sub ? std::max(2, scale * 2) : 0;

        const int pad_x = 10 * scale;
        const int pad_y = 6 * scale;
        const int theme = std::clamp(spec.accent_theme, 0, 3);
        const int bar_w = (theme == 3) ? 0 : std::max(3, 3 * scale);

        const int max_head_chars = std::max(1, (frame.width - pad_x * 4) / std::max(1, char_adv));
        const int head_count = static_cast<int>(
            std::min<std::size_t>(spec.headline.size(), static_cast<std::size_t>(max_head_chars)));
        const int head_w = head_count * char_adv - scale;

        const int max_sub_chars = std::max(1, (frame.width - pad_x * 4) / std::max(1, sub_char_adv));
        const int sub_count = has_sub
            ? static_cast<int>(std::min<std::size_t>(spec.subtitle.size(), static_cast<std::size_t>(max_sub_chars)))
            : 0;
        const int sub_w = has_sub ? (sub_count * sub_char_adv - sub_scale) : 0;

        const int text_w = std::max(head_w, sub_w);
        const int content_h = glyph_h + line_gap + sub_glyph_h;
        const int box_w = std::min(frame.width - 8, bar_w + pad_x * 2 + text_w);
        const int box_h = std::min(frame.height - 8, content_h + pad_y * 2);

        const int margin_x = spec.safe_margin ? std::max(8, frame.width / 10) : std::max(6, frame.width / 24);
        const int margin_y = spec.safe_margin ? std::max(8, frame.height / 10) : std::max(6, frame.height / 18);

        const int pos = std::clamp(spec.position_mode, 0, 8);
        int box_x = margin_x;
        if (pos == 1 || pos == 2 || pos == 7) {
            box_x = (frame.width - box_w) / 2;
        } else if (pos == 3 || pos == 5 || pos == 8) {
            box_x = frame.width - margin_x - box_w;
        }

        int box_y = frame.height - margin_y - box_h;
        if (pos == 2 || pos == 4 || pos == 5) {
            box_y = margin_y;
        } else if (pos == 6 || pos == 7 || pos == 8) {
            box_y = (frame.height - box_h) / 2;
        }

        const float off_x_pct = std::isfinite(spec.offset_x_pct)
            ? std::clamp(spec.offset_x_pct, -45.0F, 45.0F)
            : 0.0F;
        const float off_y_pct = std::isfinite(spec.offset_y_pct)
            ? std::clamp(spec.offset_y_pct, -45.0F, 45.0F)
            : 0.0F;
        box_x += static_cast<int>(std::lround((off_x_pct / 100.0F) * static_cast<float>(frame.width)));
        box_y += static_cast<int>(std::lround((off_y_pct / 100.0F) * static_cast<float>(frame.height)));
        box_x = std::clamp(box_x, 0, std::max(0, frame.width - box_w));
        box_y = std::clamp(box_y, 0, std::max(0, frame.height - box_h));

        auto blend_pixel = [&](int px, int py, std::uint8_t r, std::uint8_t g, std::uint8_t b, float a) {
            if (px < 0 || py < 0 || px >= frame.width || py >= frame.height) {
                return;
            }
            const std::size_t idx =
                (static_cast<std::size_t>(py) * static_cast<std::size_t>(frame.width) +
                 static_cast<std::size_t>(px)) * 4ULL;
            const float inv = 1.0F - a;
            frame.pixels[idx + 0] = static_cast<std::uint8_t>(std::clamp(
                std::lround(static_cast<float>(frame.pixels[idx + 0]) * inv + static_cast<float>(r) * a), 0L, 255L));
            frame.pixels[idx + 1] = static_cast<std::uint8_t>(std::clamp(
                std::lround(static_cast<float>(frame.pixels[idx + 1]) * inv + static_cast<float>(g) * a), 0L, 255L));
            frame.pixels[idx + 2] = static_cast<std::uint8_t>(std::clamp(
                std::lround(static_cast<float>(frame.pixels[idx + 2]) * inv + static_cast<float>(b) * a), 0L, 255L));
            frame.pixels[idx + 3] = 255U;
        };

        std::uint8_t ar = 224U;
        std::uint8_t ag = 178U;
        std::uint8_t ab = 72U;
        if (theme == 1) {
            ar = 88U;
            ag = 178U;
            ab = 240U;
        } else if (theme == 2) {
            ar = 232U;
            ag = 74U;
            ab = 68U;
        }

        const float box_op = std::isfinite(spec.box_opacity)
            ? std::clamp(spec.box_opacity, 0.0F, 1.0F)
            : 0.72F;
        const float bg_alpha = box_op * clamped_alpha;
        const float accent_alpha = 0.92F * clamped_alpha;
        if (bar_w > 0 || bg_alpha > 0.01F) {
            for (int y = box_y; y < box_y + box_h; ++y) {
                for (int x = box_x; x < box_x + box_w; ++x) {
                    if (x < box_x + bar_w) {
                        blend_pixel(x, y, ar, ag, ab, accent_alpha);
                    } else if (bg_alpha > 0.01F) {
                        blend_pixel(x, y, 16U, 20U, 28U, bg_alpha);
                    }
                }
            }
        }

        auto draw_line = [&](std::string_view line_text, int count, int x0, int y0, int g_scale, int adv,
                             std::uint8_t fr, std::uint8_t fg, std::uint8_t fb, float fg_a) {
            const int shadow_off = std::max(1, g_scale / 2);
            const float shadow_a = 0.65F * clamped_alpha;
            for (int ci = 0; ci < count; ++ci) {
                const auto& rows = glyph_rows(line_text[static_cast<std::size_t>(ci)]);
                const int gx = x0 + ci * adv;
                for (int row = 0; row < 7; ++row) {
                    const std::uint8_t bits = rows[static_cast<std::size_t>(row)];
                    for (int col = 0; col < 5; ++col) {
                        if ((bits & (1U << (4 - col))) == 0U) {
                            continue;
                        }
                        for (int sy = 0; sy < g_scale; ++sy) {
                            for (int sx = 0; sx < g_scale; ++sx) {
                                const int px = gx + col * g_scale + sx;
                                const int py = y0 + row * g_scale + sy;
                                if (px >= box_x + box_w - 2 || py >= box_y + box_h - 1) {
                                    continue;
                                }
                                if (px + shadow_off < box_x + box_w - 1 &&
                                    py + shadow_off < box_y + box_h - 1) {
                                    blend_pixel(px + shadow_off, py + shadow_off, 8U, 10U, 14U, shadow_a);
                                }
                                blend_pixel(px, py, fr, fg, fb, fg_a);
                            }
                        }
                    }
                }
            }
        };

        const int text_x0 = box_x + bar_w + pad_x;
        const int text_y0 = box_y + pad_y;
        const float fg_alpha = 0.96F * clamped_alpha;
        draw_line(spec.headline, head_count, text_x0, text_y0, scale, char_adv,
                  245U, 242U, 232U, fg_alpha);
        if (has_sub) {
            draw_line(spec.subtitle, sub_count, text_x0, text_y0 + glyph_h + line_gap,
                      sub_scale, sub_char_adv, 205U, 212U, 224U, 0.92F * clamped_alpha);
        }
    }

    void burn_title_overlay_rgba(
        RgbaFrame& frame,
        std::string_view text,
        int position_mode,
        float alpha)
    {
        TitleOverlaySpec spec;
        spec.headline = text;
        spec.position_mode = position_mode;
        burn_title_overlay_rgba(frame, spec, alpha);
    }

    void composite_transition_frame(
        const RgbaFrame& primary,
        const RgbaFrame* partner,
        TransitionType type,
        float progress,
        bool is_outgoing,
        float opacity,
        RgbaFrame& out)
    {
        if (!primary.valid()) {
            out = RgbaFrame{};
            return;
        }

        out = primary;
        const float op = std::clamp(opacity, 0.0F, 1.0F);
        const std::size_t px_count = static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height);

        if (op < 0.999F) {
            for (std::size_t i = 0; i < px_count; ++i) {
                std::uint8_t* p = out.pixels.data() + i * 4ULL;
                p[0] = clamp_u8(static_cast<int>(std::lround(static_cast<float>(p[0]) * op)));
                p[1] = clamp_u8(static_cast<int>(std::lround(static_cast<float>(p[1]) * op)));
                p[2] = clamp_u8(static_cast<int>(std::lround(static_cast<float>(p[2]) * op)));
                p[3] = 255;
            }
        }

        const float t = std::clamp(progress, 0.0F, 1.0F);
        if (type == TransitionType::none) {
            return;
        }

        if (type == TransitionType::fade_black || type == TransitionType::fade_white ||
            type == TransitionType::dip_black) {
            float fx_alpha = 0.0F;
            std::uint8_t fill_v = 0;
            if (type == TransitionType::fade_black) {
                fx_alpha = is_outgoing ? t : (1.0F - t);
                fill_v = 0;
            } else if (type == TransitionType::fade_white) {
                fx_alpha = is_outgoing ? t : (1.0F - t);
                fill_v = 255;
            } else { // dip_black
                fx_alpha = (t <= 0.5F) ? (t * 2.0F) : ((1.0F - t) * 2.0F);
                fill_v = 0;
            }
            for (std::size_t i = 0; i < px_count; ++i) {
                std::uint8_t* p = out.pixels.data() + i * 4ULL;
                p[0] = lerp_u8(p[0], fill_v, fx_alpha);
                p[1] = lerp_u8(p[1], fill_v, fx_alpha);
                p[2] = lerp_u8(p[2], fill_v, fx_alpha);
                p[3] = 255;
            }
            return;
        }

        RgbaFrame scaled_partner;
        const bool has_partner = (partner != nullptr && partner->valid());
        if (has_partner) {
            scale_rgba_into(*partner, out.width, out.height, scaled_partner);
        }

        if (type == TransitionType::cross_dissolve) {
            const float partner_alpha = is_outgoing ? t : (1.0F - t);
            if (!has_partner) {
                for (std::size_t i = 0; i < px_count; ++i) {
                    std::uint8_t* p = out.pixels.data() + i * 4ULL;
                    p[0] = lerp_u8(p[0], 0, partner_alpha);
                    p[1] = lerp_u8(p[1], 0, partner_alpha);
                    p[2] = lerp_u8(p[2], 0, partner_alpha);
                }
                return;
            }
            for (std::size_t i = 0; i < px_count; ++i) {
                std::uint8_t* dst = out.pixels.data() + i * 4ULL;
                const std::uint8_t* src2 = scaled_partner.pixels.data() + i * 4ULL;
                dst[0] = lerp_u8(dst[0], src2[0], partner_alpha);
                dst[1] = lerp_u8(dst[1], src2[1], partner_alpha);
                dst[2] = lerp_u8(dst[2], src2[2], partner_alpha);
                dst[3] = 255;
            }
            return;
        }

        if (type == TransitionType::wipe_left || type == TransitionType::wipe_right) {
            const float reveal = is_outgoing ? t : (1.0F - t);
            const int split_x = static_cast<int>(std::lround(static_cast<float>(out.width) * reveal));
            for (int y = 0; y < out.height; ++y) {
                std::uint8_t* dst_row = out.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) * 4ULL;
                const std::uint8_t* p_row = has_partner
                                                ? (scaled_partner.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) * 4ULL)
                                                : nullptr;
                for (int x = 0; x < out.width; ++x) {
                    const bool use_partner =
                        (type == TransitionType::wipe_left) ? (x < split_x) : (x >= (out.width - split_x));
                    if (use_partner) {
                        std::uint8_t* dp = dst_row + static_cast<std::size_t>(x) * 4ULL;
                        if (p_row != nullptr) {
                            const std::uint8_t* sp = p_row + static_cast<std::size_t>(x) * 4ULL;
                            dp[0] = sp[0];
                            dp[1] = sp[1];
                            dp[2] = sp[2];
                        } else {
                            dp[0] = 0;
                            dp[1] = 0;
                            dp[2] = 0;
                        }
                        dp[3] = 255;
                    }
                }
            }
        }
    }

    void render_slate_rgba_frame(
        int width,
        int height,
        std::uint32_t accent_rgb,
        double phase_seconds,
        RgbaFrame& out)
    {
        out.width = std::max(16, width);
        out.height = std::max(16, height);
        out.pixels.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 4ULL);

        const int ar = static_cast<int>((accent_rgb >> 16) & 0xFFU);
        const int ag = static_cast<int>((accent_rgb >> 8) & 0xFFU);
        const int ab = static_cast<int>(accent_rgb & 0xFFU);

        const int cx = static_cast<int>(
            static_cast<double>(out.width) * (0.5 + 0.14 * std::sin(phase_seconds * 1.4)));
        const int cy = static_cast<int>(
            static_cast<double>(out.height) * (0.5 + 0.08 * std::cos(phase_seconds * 0.9)));

        for (int y = 0; y < out.height; ++y) {
            const float fy = static_cast<float>(y) / static_cast<float>(out.height);
            for (int x = 0; x < out.width; ++x) {
                const float fx = static_cast<float>(x) / static_cast<float>(out.width);
                const float mix = (1.0F - fx * 0.5F) * (1.0F - fy * 0.5F);
                int r = static_cast<int>(18.0F + static_cast<float>(ar) * 0.28F * mix);
                int g = static_cast<int>(22.0F + static_cast<float>(ag) * 0.28F * mix);
                int b = static_cast<int>(32.0F + static_cast<float>(ab) * 0.34F * mix);
                const int dx = x - cx;
                const int dy = y - cy;
                const int d2 = dx * dx + dy * dy;
                if ((d2 >= 780 && d2 <= 900) || (std::abs(dx) <= 10 && std::abs(dy) <= 1) ||
                    (std::abs(dy) <= 10 && std::abs(dx) <= 1)) {
                    r = std::min(255, r + 90);
                    g = std::min(255, g + 95);
                    b = std::min(255, b + 110);
                }
                std::uint8_t* dp =
                    out.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) +
                                         static_cast<std::size_t>(x)) * 4ULL;
                dp[0] = clamp_u8(r);
                dp[1] = clamp_u8(g);
                dp[2] = clamp_u8(b);
                dp[3] = 255;
            }
        }
    }

    Mp4Metadata probe_mp4_metadata(const std::filesystem::path& mp4_path) noexcept
    {
        Mp4Metadata meta;
        std::error_code ec;
        if (!std::filesystem::exists(mp4_path, ec) || ec) {
            return meta;
        }
        meta.byte_size = static_cast<std::uint64_t>(std::filesystem::file_size(mp4_path, ec));

        ScopedComMf com_mf;
        if (!com_mf.mf_init) {
            return meta;
        }

        ComPtr<IMFAttributes> attrs;
        if (SUCCEEDED(MFCreateAttributes(&attrs, 1))) {
            attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        }

        ComPtr<IMFSourceReader> reader;
        if (FAILED(MFCreateSourceReaderFromURL(mp4_path.c_str(), attrs.Get(), &reader)) || !reader) {
            return meta;
        }

        ComPtr<IMFMediaType> native_type;
        if (SUCCEEDED(reader->GetNativeMediaType(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &native_type)) &&
            native_type) {
            UINT32 w = 0;
            UINT32 h = 0;
            if (SUCCEEDED(MFGetAttributeSize(native_type.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
                meta.width = static_cast<int>(w);
                meta.height = static_cast<int>(h);
            }
            UINT32 num = 0;
            UINT32 den = 1;
            if (SUCCEEDED(MFGetAttributeRatio(native_type.Get(), MF_MT_FRAME_RATE, &num, &den)) && den > 0) {
                meta.fps = static_cast<double>(num) / static_cast<double>(den);
            }
        }

        ComPtr<IMFMediaType> audio_type;
        if (SUCCEEDED(reader->GetNativeMediaType(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &audio_type)) &&
            audio_type) {
            meta.has_audio = true;
        }

        PROPVARIANT var{};
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(
                static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
            ULONGLONG dur_hns = 0;
            if (var.vt == VT_UI8) {
                dur_hns = var.uhVal.QuadPart;
            } else if (var.vt == VT_I8 && var.hVal.QuadPart > 0) {
                dur_hns = static_cast<ULONGLONG>(var.hVal.QuadPart);
            }
            meta.duration_seconds = static_cast<double>(dur_hns) / 10'000'000.0;
        }
        PropVariantClear(&var);

        meta.valid = (meta.width > 0 && meta.height > 0);
        return meta;
    }

    bool write_png_rgba(
        const RgbaFrame& frame,
        const std::filesystem::path& png_path,
        std::string* out_error) noexcept
    {
        if (!frame.valid()) {
            if (out_error) {
                *out_error = "Invalid RGBA frame buffer.";
            }
            return false;
        }

        try {
            ScopedCom com_only;
            if (png_path.has_parent_path()) {
                std::error_code ec;
                std::filesystem::create_directories(png_path.parent_path(), ec);
            }

        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        if (FAILED(hr) || !factory) {
            if (out_error) {
                *out_error = "Failed to create WIC imaging factory.";
            }
            return false;
        }

        ComPtr<IWICStream> stream;
        hr = factory->CreateStream(&stream);
        if (FAILED(hr) || !stream) {
            return false;
        }
        hr = stream->InitializeFromFilename(png_path.c_str(), GENERIC_WRITE);
        if (FAILED(hr)) {
            if (out_error) {
                *out_error = "Cannot open PNG destination path.";
            }
            return false;
        }

        ComPtr<IWICBitmapEncoder> encoder;
        hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (FAILED(hr) || !encoder) {
            return false;
        }
        hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (FAILED(hr)) {
            return false;
        }

        ComPtr<IWICBitmapFrameEncode> frame_enc;
        hr = encoder->CreateNewFrame(&frame_enc, nullptr);
        if (FAILED(hr) || !frame_enc) {
            return false;
        }
        hr = frame_enc->Initialize(nullptr);
        if (FAILED(hr)) {
            return false;
        }
        hr = frame_enc->SetSize(static_cast<UINT>(frame.width), static_cast<UINT>(frame.height));
        if (FAILED(hr)) {
            return false;
        }

        WICPixelFormatGUID pix_fmt = GUID_WICPixelFormat32bppRGBA;
        hr = frame_enc->SetPixelFormat(&pix_fmt);
        if (FAILED(hr)) {
            return false;
        }

        std::vector<std::uint8_t> mutable_bytes;
        const std::uint8_t* write_ptr = frame.pixels.data();
        if (pix_fmt == GUID_WICPixelFormat32bppBGRA) {
            mutable_bytes.resize(frame.pixels.size());
            for (std::size_t i = 0; i < frame.pixels.size(); i += 4) {
                mutable_bytes[i + 0] = frame.pixels[i + 2];
                mutable_bytes[i + 1] = frame.pixels[i + 1];
                mutable_bytes[i + 2] = frame.pixels[i + 0];
                mutable_bytes[i + 3] = frame.pixels[i + 3];
            }
            write_ptr = mutable_bytes.data();
        }

        const UINT stride = static_cast<UINT>(frame.width * 4);
        const UINT buf_size = stride * static_cast<UINT>(frame.height);
        hr = frame_enc->WritePixels(
            static_cast<UINT>(frame.height),
            stride,
            buf_size,
            const_cast<BYTE*>(write_ptr));
        if (FAILED(hr)) {
            return false;
        }
        hr = frame_enc->Commit();
        if (FAILED(hr)) {
            return false;
        }
        hr = encoder->Commit();
        return SUCCEEDED(hr);
        } catch (...) {
            if (out_error) {
                *out_error = "Unexpected exception while writing PNG.";
            }
            return false;
        }
    }

    bool write_png_rgba_atomic(
        const RgbaFrame& frame,
        const std::filesystem::path& png_path,
        std::string* out_error) noexcept
    {
        if (png_path.empty()) {
            if (out_error) {
                *out_error = "Empty PNG destination path.";
            }
            return false;
        }
        std::filesystem::path tmp_path = png_path;
        tmp_path += L".tmp";
        if (!write_png_rgba(frame, tmp_path, out_error)) {
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            return false;
        }
        if (!MoveFileExW(tmp_path.c_str(), png_path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            if (out_error) {
                *out_error = "Failed moving PNG into final destination (Windows error " +
                             std::to_string(GetLastError()) + ").";
            }
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            return false;
        }
        return true;
    }

    PngMetadata probe_png_metadata(const std::filesystem::path& png_path) noexcept
    {
        PngMetadata meta{};
        try {
            std::error_code ec;
            if (png_path.empty() || !std::filesystem::is_regular_file(png_path, ec) || ec) {
                return meta;
            }
            meta.byte_size = static_cast<std::uint64_t>(std::filesystem::file_size(png_path, ec));
            if (ec || meta.byte_size == 0ULL) {
                return meta;
            }
            ScopedCom com_only;
            ComPtr<IWICImagingFactory> factory;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&factory))) || !factory) {
                return meta;
            }
            ComPtr<IWICBitmapDecoder> decoder;
            if (FAILED(factory->CreateDecoderFromFilename(
                    png_path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
                !decoder) {
                return meta;
            }
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
                return meta;
            }
            UINT w = 0;
            UINT h = 0;
            if (FAILED(frame->GetSize(&w, &h)) || w < 16 || h < 16 || w > 16384 || h > 16384) {
                return meta;
            }
            meta.width = static_cast<int>(w);
            meta.height = static_cast<int>(h);
            meta.valid = true;
        } catch (...) {
            meta = PngMetadata{};
        }
        return meta;
    }

    bool read_png_rgba(
        const std::filesystem::path& png_path,
        int max_w,
        int max_h,
        RgbaFrame& out_frame,
        std::string* out_error) noexcept
    {
        try {
            std::error_code ec;
            if (png_path.empty() || !std::filesystem::is_regular_file(png_path, ec) || ec) {
                if (out_error) {
                    *out_error = "PNG file does not exist.";
                }
                return false;
            }
            ScopedCom com_only;
            ComPtr<IWICImagingFactory> factory;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&factory))) || !factory) {
                if (out_error) {
                    *out_error = "Failed to initialize WIC factory.";
                }
                return false;
            }
            ComPtr<IWICBitmapDecoder> decoder;
            if (FAILED(factory->CreateDecoderFromFilename(
                    png_path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
                !decoder) {
                if (out_error) {
                    *out_error = "Failed to decode PNG image.";
                }
                return false;
            }
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
                return false;
            }
            UINT src_w = 0;
            UINT src_h = 0;
            if (FAILED(frame->GetSize(&src_w, &src_h)) ||
                src_w < 16 || src_h < 16 || src_w > 16384 || src_h > 16384) {
                return false;
            }

            ComPtr<IWICBitmapSource> source = frame;
            UINT dst_w = src_w;
            UINT dst_h = src_h;
            const int safe_mw = std::clamp(max_w, 16, 16384);
            const int safe_mh = std::clamp(max_h, 16, 16384);
            if (static_cast<int>(dst_w) > safe_mw || static_cast<int>(dst_h) > safe_mh) {
                const double scale = std::min(
                    static_cast<double>(safe_mw) / static_cast<double>(src_w),
                    static_cast<double>(safe_mh) / static_cast<double>(src_h));
                dst_w = static_cast<UINT>(std::max(16, static_cast<int>(std::llround(static_cast<double>(src_w) * scale)) & ~1));
                dst_h = static_cast<UINT>(std::max(16, static_cast<int>(std::llround(static_cast<double>(src_h) * scale)) & ~1));
                ComPtr<IWICBitmapScaler> scaler;
                if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler &&
                    SUCCEEDED(scaler->Initialize(source.Get(), dst_w, dst_h, WICBitmapInterpolationModeFant))) {
                    source = scaler;
                } else {
                    dst_w = src_w;
                    dst_h = src_h;
                }
            }

            ComPtr<IWICFormatConverter> conv;
            if (FAILED(factory->CreateFormatConverter(&conv)) || !conv) {
                return false;
            }
            if (FAILED(conv->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA,
                                        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                return false;
            }

            const UINT stride = dst_w * 4U;
            const UINT buf_bytes = stride * dst_h;
            out_frame.width = static_cast<int>(dst_w);
            out_frame.height = static_cast<int>(dst_h);
            out_frame.pixels.resize(buf_bytes);
            if (FAILED(conv->CopyPixels(nullptr, stride, buf_bytes, out_frame.pixels.data()))) {
                out_frame = RgbaFrame{};
                return false;
            }
            return out_frame.valid();
        } catch (...) {
            out_frame = RgbaFrame{};
            if (out_error) {
                *out_error = "Unexpected exception while reading PNG.";
            }
            return false;
        }
    }

    std::filesystem::path resolve_unique_export_path(
        const std::filesystem::path& requested_path,
        bool overwrite_existing) noexcept
    {
        try {
            if (overwrite_existing || requested_path.empty()) {
                return requested_path;
            }
            std::error_code ec;
            if (!std::filesystem::exists(requested_path, ec)) {
                return requested_path;
            }
            const std::filesystem::path parent = requested_path.parent_path();
            const std::filesystem::path stem = requested_path.stem();
            const std::filesystem::path ext = requested_path.extension();
            for (int index = 1; index <= 9999; ++index) {
                std::filesystem::path candidate =
                    parent / std::filesystem::path{stem.native() + L" (" + std::to_wstring(index) + L")" + ext.native()};
                if (!std::filesystem::exists(candidate, ec)) {
                    return candidate;
                }
            }
            return parent / std::filesystem::path{
                stem.native() + L" (" + std::to_wstring(GetTickCount64()) + L")" + ext.native()};
        } catch (...) {
            return requested_path;
        }
    }

    std::vector<float> extract_mp4_waveform_peaks(
        const std::filesystem::path& mp4_path,
        std::size_t bucket_count) noexcept
    {
        try {
            if (bucket_count == 0) {
                return {};
            }

        ScopedComMf com_mf;
        if (!com_mf.mf_init) {
            return {};
        }

        ComPtr<IMFSourceReader> reader;
        if (!open_audio_pcm_reader(mp4_path, reader)) {
            return {};
        }

        // Collapse every 480 stereo frames (10 ms) into a compact peak value before final binning.
        constexpr std::size_t kBlockFrames = 480ULL;
        std::vector<float> coarse_peaks;
        float block_max = 0.0F;
        std::size_t block_pos = 0;

        for (;;) {
            DWORD stream_idx = 0;
            DWORD flags = 0;
            LONGLONG sample_hns = 0;
            ComPtr<IMFSample> sample;
            const HRESULT hr = reader->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                0,
                &stream_idx,
                &flags,
                &sample_hns,
                &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                break;
            }
            if (!sample) {
                continue;
            }

            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) {
                continue;
            }

            BYTE* data = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(buf->Lock(&data, nullptr, &len)) && data != nullptr && len >= 4U) {
                const auto* pcm = reinterpret_cast<const std::int16_t*>(data);
                const std::size_t frame_count = static_cast<std::size_t>(len) / 4ULL;
                for (std::size_t i = 0; i < frame_count; ++i) {
                    const float l = std::abs(static_cast<float>(pcm[i * 2ULL])) / 32768.0F;
                    const float r = std::abs(static_cast<float>(pcm[i * 2ULL + 1ULL])) / 32768.0F;
                    block_max = std::max(block_max, std::max(l, r));
                    ++block_pos;
                    if (block_pos >= kBlockFrames) {
                        coarse_peaks.push_back(std::clamp(block_max, 0.0F, 1.0F));
                        block_max = 0.0F;
                        block_pos = 0;
                    }
                }
                buf->Unlock();
            }
        }

        if (block_pos > 0) {
            coarse_peaks.push_back(std::clamp(block_max, 0.0F, 1.0F));
        }
        if (coarse_peaks.empty()) {
            return {};
        }

        std::vector<float> buckets(bucket_count, 0.0F);
        for (std::size_t b = 0; b < bucket_count; ++b) {
            const std::size_t start_idx = (b * coarse_peaks.size()) / bucket_count;
            std::size_t end_idx = ((b + 1ULL) * coarse_peaks.size()) / bucket_count;
            if (end_idx <= start_idx) {
                end_idx = std::min(coarse_peaks.size(), start_idx + 1ULL);
            }
            float peak = 0.0F;
            for (std::size_t k = start_idx; k < end_idx; ++k) {
                peak = std::max(peak, coarse_peaks[k]);
            }
            buckets[b] = peak;
        }
        return buckets;
        } catch (...) {
            return {};
        }
    }

    bool decode_mp4_audio_segment(
        const std::filesystem::path& mp4_path,
        Timestamp source_start,
        Timestamp source_end,
        std::vector<std::int16_t>& out_pcm_48k_stereo) noexcept
    {
        try {
            out_pcm_48k_stereo.clear();
            if (source_end <= source_start) {
                return true;
            }

        ScopedComMf com_mf;
        if (!com_mf.mf_init) {
            return false;
        }

        ComPtr<IMFSourceReader> reader;
        if (!open_audio_pcm_reader(mp4_path, reader)) {
            return false;
        }

        const std::int64_t start_us = std::max<std::int64_t>(0, source_start.count());
        const std::int64_t end_us = std::max<std::int64_t>(start_us, source_end.count());
        const std::size_t total_frames = static_cast<std::size_t>(
            std::max<std::int64_t>(1, ((end_us - start_us) * 48000LL) / 1'000'000LL));
        out_pcm_48k_stereo.assign(total_frames * 2ULL, 0);

        const LONGLONG seek_hns = static_cast<LONGLONG>(std::max<std::int64_t>(0, start_us - 100'000LL)) * 10LL;
        PROPVARIANT pos{};
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = seek_hns;
        (void)reader->SetCurrentPosition(GUID_NULL, pos);
        PropVariantClear(&pos);

        const LONGLONG start_hns = static_cast<LONGLONG>(start_us) * 10LL;
        const LONGLONG end_hns = static_cast<LONGLONG>(end_us) * 10LL;

        for (;;) {
            DWORD stream_idx = 0;
            DWORD flags = 0;
            LONGLONG sample_hns = 0;
            ComPtr<IMFSample> sample;
            const HRESULT hr = reader->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                0,
                &stream_idx,
                &flags,
                &sample_hns,
                &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                break;
            }
            if (!sample) {
                continue;
            }
            if (sample_hns >= end_hns) {
                break;
            }

            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) {
                continue;
            }
            BYTE* data = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(buf->Lock(&data, nullptr, &len)) && data != nullptr && len >= 4U) {
                const auto* pcm = reinterpret_cast<const std::int16_t*>(data);
                const std::size_t frames_in_sample = static_cast<std::size_t>(len) / 4ULL;
                const LONGLONG sample_dur_hns =
                    (static_cast<LONGLONG>(frames_in_sample) * 10'000'000LL) / 48000LL;
                if (sample_hns + sample_dur_hns > start_hns) {
                    std::size_t src_skip = 0;
                    if (sample_hns < start_hns) {
                        src_skip = static_cast<std::size_t>(
                            ((start_hns - sample_hns) * 48000LL) / 10'000'000LL);
                    }
                    const LONGLONG aligned_hns =
                        sample_hns + (static_cast<LONGLONG>(src_skip) * 10'000'000LL) / 48000LL;
                    const std::size_t dst_offset = (aligned_hns > start_hns)
                        ? static_cast<std::size_t>(((aligned_hns - start_hns) * 48000LL) / 10'000'000LL)
                        : 0ULL;
                    if (src_skip < frames_in_sample && dst_offset < total_frames) {
                        const std::size_t copy_frames =
                            std::min(frames_in_sample - src_skip, total_frames - dst_offset);
                        std::memcpy(
                            out_pcm_48k_stereo.data() + dst_offset * 2ULL,
                            pcm + src_skip * 2ULL,
                            copy_frames * 2ULL * sizeof(std::int16_t));
                    }
                }
                buf->Unlock();
            }
        }
        return true;
        } catch (...) {
            out_pcm_48k_stereo.clear();
            return false;
        }
    }
} // namespace skyrim_cinema
