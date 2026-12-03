#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <wrl/client.h>

#include "skyrim_cinema/audio_playback.h"
#include "skyrim_cinema/video_compositor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000U
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000U
#endif

namespace skyrim_cinema {

namespace {

constexpr std::uint32_t kSampleRate = 48000U;
constexpr std::uint16_t kChannels = 2U;
constexpr std::size_t kMaxCachedAudioTakes = 4U;
constexpr Timestamp::rep kSeekSnapThresholdUs = 220'000LL;

void sample_pcm_48k_linear(const std::vector<std::int16_t>& pcm,
                           Timestamp source_time,
                           float gain,
                           float& accum_l,
                           float& accum_r) noexcept
{
    if (gain <= 0.0F || source_time.count() < 0) {
        return;
    }
    const std::size_t total_frames = pcm.size() / 2U;
    if (total_frames == 0U) {
        return;
    }
    const double frame_pos =
        (static_cast<double>(source_time.count()) * static_cast<double>(kSampleRate)) / 1'000'000.0;
    if (frame_pos < 0.0) {
        return;
    }
    const auto f0 = static_cast<std::size_t>(frame_pos);
    if (f0 >= total_frames) {
        return;
    }
    const std::size_t f1 = (f0 + 1U < total_frames) ? (f0 + 1U) : f0;
    const double frac = frame_pos - static_cast<double>(f0);
    const double l =
        static_cast<double>(pcm[f0 * 2U]) * (1.0 - frac) +
        static_cast<double>(pcm[f1 * 2U]) * frac;
    const double r =
        static_cast<double>(pcm[f0 * 2U + 1U]) * (1.0 - frac) +
        static_cast<double>(pcm[f1 * 2U + 1U]) * frac;
    accum_l += static_cast<float>(l) * gain;
    accum_r += static_cast<float>(r) * gain;
}

std::int16_t clamp_int16(float value) noexcept
{
    const float clamped = std::clamp(value, -32768.0F, 32767.0F);
    return static_cast<std::int16_t>(std::lround(clamped));
}

float transition_primary_gain(TransitionType type, bool outgoing, float progress) noexcept
{
    const float p = std::clamp(progress, 0.0F, 1.0F);
    switch (type) {
    case TransitionType::fade_black:
    case TransitionType::fade_white:
        return outgoing ? (1.0F - p) : p;
    case TransitionType::dip_black:
        return std::abs(2.0F * p - 1.0F);
    case TransitionType::cross_dissolve:
        return outgoing ? (1.0F - p) : p;
    case TransitionType::wipe_left:
    case TransitionType::wipe_right:
    case TransitionType::none:
    default:
        return 1.0F;
    }
}

float transition_partner_gain(TransitionType type, bool outgoing, float progress) noexcept
{
    if (type != TransitionType::cross_dissolve) {
        return 0.0F;
    }
    const float p = std::clamp(progress, 0.0F, 1.0F);
    return outgoing ? p : (1.0F - p);
}

struct WasapiRenderDevice {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    Microsoft::WRL::ComPtr<IMMDevice> device;
    Microsoft::WRL::ComPtr<IAudioClient> audio_client;
    Microsoft::WRL::ComPtr<IAudioRenderClient> render_client;
    std::uint32_t buffer_frames{0};
    bool initialized{false};
    bool started{false};

    void reset() noexcept
    {
        if (audio_client && started) {
            (void)audio_client->Stop();
            (void)audio_client->Reset();
        }
        started = false;
        initialized = false;
        buffer_frames = 0;
        render_client.Reset();
        audio_client.Reset();
        device.Reset();
        enumerator.Reset();
    }

    bool ensure_ready(std::string& out_error)
    {
        if (initialized && audio_client && render_client) {
            return true;
        }
        reset();

        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_ALL,
            IID_PPV_ARGS(&enumerator));
        if (FAILED(hr) || !enumerator) {
            out_error = "CoCreateInstance(MMDeviceEnumerator) failed.";
            return false;
        }

        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (FAILED(hr) || !device) {
            out_error = "No default WASAPI audio render endpoint available.";
            reset();
            return false;
        }

        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(audio_client.GetAddressOf()));
        if (FAILED(hr) || !audio_client) {
            out_error = "IMMDevice::Activate(IAudioClient) failed.";
            reset();
            return false;
        }

        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = kChannels;
        wf.nSamplesPerSec = kSampleRate;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = static_cast<WORD>(wf.nChannels * (wf.wBitsPerSample / 8U));
        wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
        wf.cbSize = 0;

        constexpr REFERENCE_TIME kBufferDuration100ns = 1'000'000LL;  // 100 ms
        const DWORD flags =
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        hr = audio_client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            flags,
            kBufferDuration100ns,
            0,
            &wf,
            nullptr);
        if (FAILED(hr)) {
            out_error = "IAudioClient::Initialize(48kHz stereo PCM) failed.";
            reset();
            return false;
        }

        hr = audio_client->GetBufferSize(&buffer_frames);
        if (FAILED(hr) || buffer_frames == 0U) {
            out_error = "IAudioClient::GetBufferSize failed.";
            reset();
            return false;
        }

        hr = audio_client->GetService(IID_PPV_ARGS(&render_client));
        if (FAILED(hr) || !render_client) {
            out_error = "IAudioClient::GetService(IAudioRenderClient) failed.";
            reset();
            return false;
        }

        initialized = true;
        out_error.clear();
        return true;
    }

    bool start_stream() noexcept
    {
        if (!initialized || !audio_client) {
            return false;
        }
        if (started) {
            return true;
        }
        const HRESULT hr = audio_client->Start();
        if (FAILED(hr)) {
            return false;
        }
        started = true;
        return true;
    }

    void stop_and_flush() noexcept
    {
        if (!initialized || !audio_client) {
            return;
        }
        if (started) {
            (void)audio_client->Stop();
            (void)audio_client->Reset();
            started = false;
        }
    }
};

}  // namespace

StereoPeakLevels compute_stereo_peak_levels(
    const std::vector<std::int16_t>& stereo_pcm) noexcept
{
    int max_l = 0;
    int max_r = 0;
    for (std::size_t i = 0; i + 1U < stereo_pcm.size(); i += 2U) {
        const int abs_l = std::abs(static_cast<int>(stereo_pcm[i]));
        const int abs_r = std::abs(static_cast<int>(stereo_pcm[i + 1U]));
        if (abs_l > max_l) {
            max_l = abs_l;
        }
        if (abs_r > max_r) {
            max_r = abs_r;
        }
    }
    constexpr float kInvFullScale = 1.0F / 32768.0F;
    StereoPeakLevels out;
    out.left = std::clamp(static_cast<float>(max_l) * kInvFullScale, 0.0F, 1.0F);
    out.right = std::clamp(static_cast<float>(max_r) * kInvFullScale, 0.0F, 1.0F);
    return out;
}

void mix_timeline_pcm_window(
    const EditSequence& sequence,
    Timestamp timeline_start,
    std::size_t frame_count,
    const std::function<const std::vector<std::int16_t>*(const std::string& take_id)>& pcm_lookup,
    float master_volume,
    bool master_muted,
    std::vector<std::int16_t>& out_stereo_pcm)
{
    out_stereo_pcm.assign(frame_count * 2U, 0);
    if (frame_count == 0U || master_muted || master_volume <= 0.0F || !pcm_lookup) {
        return;
    }

    const float clamped_master = std::clamp(master_volume, 0.0F, 2.0F);
    const auto& clips = sequence.clips();
    const auto& clip_ends = sequence.clip_ends();
    if (clips.empty() || clip_ends.size() != clips.size()) {
        return;
    }

    std::size_t clip_idx = 0;
    if (timeline_start > Timestamp::zero()) {
        const auto it = std::upper_bound(clip_ends.begin(), clip_ends.end(), timeline_start);
        clip_idx = static_cast<std::size_t>(it - clip_ends.begin());
    }

    std::size_t cached_primary_idx = clips.size();
    const std::vector<std::int16_t>* cached_primary_pcm = nullptr;
    std::size_t cached_partner_idx = clips.size();
    const std::vector<std::int16_t>* cached_partner_pcm = nullptr;

    for (std::size_t frame = 0; frame < frame_count; ++frame) {
        const auto offset_us = static_cast<Timestamp::rep>(
            std::llround((static_cast<double>(frame) * 1'000'000.0) / static_cast<double>(kSampleRate)));
        const Timestamp t{timeline_start.count() + offset_us};
        if (t < Timestamp::zero()) {
            continue;
        }

        while (clip_idx < clips.size() && t >= clip_ends[clip_idx]) {
            ++clip_idx;
        }
        if (clip_idx >= clips.size()) {
            break;
        }

        const EditClip& clip = clips[clip_idx];
        const Timestamp clip_start = (clip_idx == 0U) ? Timestamp::zero() : clip_ends[clip_idx - 1U];
        const Timestamp clip_dur = clip_ends[clip_idx] - clip_start;
        const Timestamp local_time = t - clip_start;
        const auto src_span = (clip.source_out - clip.source_in).count();
        const auto src_offset = std::clamp<Timestamp::rep>(
            static_cast<Timestamp::rep>(std::llround(static_cast<double>(local_time.count()) * clip.speed)),
            0,
            src_span);
        const Timestamp source_time = clip.source_in + Timestamp{src_offset};

        const Timestamp half_dur{std::max<Timestamp::rep>(0, clip_dur.count() / 2)};
        const Timestamp in_dur = std::min(clip.transition_in.duration, half_dur);
        const Timestamp out_dur = std::min(clip.transition_out.duration, half_dur);

        TransitionType active_transition = TransitionType::none;
        bool transition_is_outgoing = false;
        float transition_progress = 0.0F;
        std::size_t partner_idx = clips.size();
        Timestamp partner_source_time{};

        if (clip.transition_in.type != TransitionType::none &&
            in_dur > Timestamp::zero() &&
            local_time < in_dur) {
            active_transition = clip.transition_in.type;
            transition_is_outgoing = false;
            transition_progress = std::clamp(
                static_cast<float>(static_cast<double>(local_time.count()) /
                                   static_cast<double>(in_dur.count())),
                0.0F,
                1.0F);
            if (clip_idx > 0U && clip.transition_in.type == TransitionType::cross_dissolve) {
                partner_idx = clip_idx - 1U;
                const EditClip& prev = clips[partner_idx];
                const auto back = Timestamp{static_cast<Timestamp::rep>(
                    std::llround(static_cast<double>((in_dur - local_time).count()) * prev.speed))};
                partner_source_time = std::clamp(prev.source_out - back, prev.source_in, prev.source_out);
            }
        } else if (clip.transition_out.type != TransitionType::none &&
                   out_dur > Timestamp::zero() &&
                   local_time >= (clip_dur - out_dur)) {
            const Timestamp into_out = local_time - (clip_dur - out_dur);
            active_transition = clip.transition_out.type;
            transition_is_outgoing = true;
            transition_progress = std::clamp(
                static_cast<float>(static_cast<double>(into_out.count()) /
                                   static_cast<double>(out_dur.count())),
                0.0F,
                1.0F);
            if (clip_idx + 1U < clips.size() && clip.transition_out.type == TransitionType::cross_dissolve) {
                partner_idx = clip_idx + 1U;
                const EditClip& next = clips[partner_idx];
                const auto fwd = Timestamp{static_cast<Timestamp::rep>(
                    std::llround(static_cast<double>(into_out.count()) * next.speed))};
                partner_source_time = std::clamp(next.source_in + fwd, next.source_in, next.source_out);
            }
        }

        float primary_gain = clip.muted ? 0.0F : std::clamp(clip.volume, 0.0F, 2.0F);
        primary_gain *= transition_primary_gain(
            active_transition, transition_is_outgoing, transition_progress);

        float mix_l = 0.0F;
        float mix_r = 0.0F;

        if (primary_gain > 0.0F && !clip.take_id.empty()) {
            if (cached_primary_idx != clip_idx) {
                cached_primary_idx = clip_idx;
                cached_primary_pcm = pcm_lookup(clip.take_id);
            }
            if (cached_primary_pcm != nullptr) {
                sample_pcm_48k_linear(*cached_primary_pcm, source_time, primary_gain, mix_l, mix_r);
            }
        }

        float partner_gain = transition_partner_gain(
            active_transition, transition_is_outgoing, transition_progress);
        if (partner_gain > 0.0F && partner_idx < clips.size()) {
            const EditClip& partner_clip = clips[partner_idx];
            const float partner_clip_gain =
                partner_clip.muted ? 0.0F : std::clamp(partner_clip.volume, 0.0F, 2.0F);
            partner_gain *= partner_clip_gain;
            if (partner_gain > 0.0F && !partner_clip.take_id.empty()) {
                if (cached_partner_idx != partner_idx) {
                    cached_partner_idx = partner_idx;
                    cached_partner_pcm = pcm_lookup(partner_clip.take_id);
                }
                if (cached_partner_pcm != nullptr) {
                    sample_pcm_48k_linear(
                        *cached_partner_pcm, partner_source_time, partner_gain, mix_l, mix_r);
                }
            }
        }

        out_stereo_pcm[frame * 2U] = clamp_int16(mix_l * clamped_master);
        out_stereo_pcm[frame * 2U + 1U] = clamp_int16(mix_r * clamped_master);
    }
}

AudioPlaybackEngine::AudioPlaybackEngine()
{
    std::lock_guard<std::mutex> lock(mutex_);
    started_ = true;
    worker_ = std::thread(&AudioPlaybackEngine::worker_loop, this);
}

AudioPlaybackEngine::~AudioPlaybackEngine()
{
    shutdown();
}

void AudioPlaybackEngine::set_takes(std::vector<AudioPlaybackTake> takes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    takes_ = std::move(takes);
}

void AudioPlaybackEngine::set_sequence(EditSequence sequence)
{
    std::lock_guard<std::mutex> lock(mutex_);
    sequence_ = std::move(sequence);
}

void AudioPlaybackEngine::update_playback_state(bool active,
                                                bool sequence_mode,
                                                std::string source_take_id,
                                                Timestamp playhead,
                                                float master_volume,
                                                bool master_muted)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (stop_requested_) {
        return;
    }
    active_ = active;
    sequence_mode_ = sequence_mode;
    source_take_id_ = std::move(source_take_id);
    desired_playhead_ = playhead;
    master_volume_ = master_volume;
    master_muted_ = master_muted;
    ++ui_update_seq_;
    cv_.notify_one();
}

void AudioPlaybackEngine::stop()
{
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = false;
    ++ui_update_seq_;
    peak_left_.store(0.0F, std::memory_order_release);
    peak_right_.store(0.0F, std::memory_order_release);
    cv_.notify_one();
}

void AudioPlaybackEngine::invalidate_file(const std::filesystem::path& mp4_path)
{
    if (mp4_path.empty()) {
        return;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (!started_ || stop_requested_) {
        pcm_cache_.clear();
        return;
    }
    const std::uint64_t target_gen = invalidate_gen_ + 1ULL;
    pending_invalidates_.push_back(mp4_path);
    cv_.notify_all();
    invalidate_cv_.wait(lock, [&]() {
        return stop_requested_ || invalidate_gen_ >= target_gen;
    });
}

void AudioPlaybackEngine::shutdown()
{
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!started_) {
            return;
        }
        stop_requested_ = true;
        active_ = false;
        cv_.notify_all();
        invalidate_cv_.notify_all();
        to_join = std::move(worker_);
        started_ = false;
    }
    if (to_join.joinable()) {
        to_join.join();
    }
    playing_.store(false, std::memory_order_release);
    peak_left_.store(0.0F, std::memory_order_release);
    peak_right_.store(0.0F, std::memory_order_release);
}

bool AudioPlaybackEngine::is_playing() const noexcept
{
    return playing_.load(std::memory_order_acquire);
}

StereoPeakLevels AudioPlaybackEngine::current_peak_levels() const noexcept
{
    return StereoPeakLevels{
        peak_left_.load(std::memory_order_acquire),
        peak_right_.load(std::memory_order_acquire),
    };
}

std::string AudioPlaybackEngine::last_error() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

void AudioPlaybackEngine::evict_lru_if_needed()
{
    while (pcm_cache_.size() > kMaxCachedAudioTakes) {
        auto oldest = std::min_element(
            pcm_cache_.begin(),
            pcm_cache_.end(),
            [](const CachedPcm& a, const CachedPcm& b) {
                return a.last_used_tick < b.last_used_tick;
            });
        if (oldest == pcm_cache_.end()) {
            break;
        }
        pcm_cache_.erase(oldest);
    }
}

const std::vector<std::int16_t>* AudioPlaybackEngine::get_or_decode_pcm(
    const std::filesystem::path& mp4_path)
{
    if (mp4_path.empty()) {
        return nullptr;
    }

    for (auto& entry : pcm_cache_) {
        if (entry.path == mp4_path) {
            entry.last_used_tick = ++cache_tick_;
            return &entry.pcm_48k_stereo;
        }
    }

    std::error_code ec;
    if (!std::filesystem::is_regular_file(mp4_path, ec)) {
        return nullptr;
    }

    const auto meta = probe_mp4_metadata(mp4_path);
    if (!meta.valid || !meta.has_audio || meta.duration_seconds <= 0.0) {
        CachedPcm empty_entry;
        empty_entry.path = mp4_path;
        empty_entry.last_used_tick = ++cache_tick_;
        pcm_cache_.push_back(std::move(empty_entry));
        evict_lru_if_needed();
        return &pcm_cache_.back().pcm_48k_stereo;
    }

    std::vector<std::int16_t> decoded;
    const auto end_us = static_cast<Timestamp::rep>(
        std::llround((meta.duration_seconds + 0.5) * 1'000'000.0));
    (void)decode_mp4_audio_segment(mp4_path, Timestamp::zero(), Timestamp{end_us}, decoded);

    CachedPcm entry;
    entry.path = mp4_path;
    entry.pcm_48k_stereo = std::move(decoded);
    entry.last_used_tick = ++cache_tick_;
    pcm_cache_.push_back(std::move(entry));
    evict_lru_if_needed();
    return &pcm_cache_.back().pcm_48k_stereo;
}

void AudioPlaybackEngine::worker_loop()
{
    struct MmcssProAudioGuard {
        using AvSetFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
        using AvRevertFn = BOOL(WINAPI*)(HANDLE);
        HMODULE avrt{nullptr};
        HANDLE task_handle{nullptr};
        AvRevertFn revert_fn{nullptr};
        MmcssProAudioGuard() noexcept {
            avrt = LoadLibraryW(L"avrt.dll");
            if (avrt != nullptr) {
                auto* set_fn = reinterpret_cast<AvSetFn>(
                    GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW"));
                revert_fn = reinterpret_cast<AvRevertFn>(
                    GetProcAddress(avrt, "AvRevertMmThreadCharacteristics"));
                if (set_fn != nullptr) {
                    DWORD task_idx = 0;
                    task_handle = set_fn(L"Pro Audio", &task_idx);
                }
            }
            if (task_handle == nullptr) {
                (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            }
        }
        ~MmcssProAudioGuard() {
            if (task_handle != nullptr && revert_fn != nullptr) {
                (void)revert_fn(task_handle);
            }
            if (avrt != nullptr) {
                FreeLibrary(avrt);
            }
        }
    } mmcss_guard;

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool owns_com = (com_hr == S_OK || com_hr == S_FALSE);

    WasapiRenderDevice wasapi;
    std::vector<std::int16_t> mix_buffer;

    bool was_active = false;
    bool prev_sequence_mode = true;
    std::string prev_source_take_id;
    Timestamp::rep worker_playhead_us = 0;
    std::uint64_t last_seen_ui_seq = 0;
    auto last_ui_arrival = std::chrono::steady_clock::now();

    while (true) {
        std::vector<std::filesystem::path> inv_paths;

        bool cur_active = false;
        bool cur_sequence_mode = true;
        std::string cur_source_take_id;
        Timestamp cur_desired_playhead = Timestamp::zero();
        std::uint64_t cur_ui_seq = 0;
        float cur_master_vol = 1.0F;
        bool cur_master_muted = false;
        std::vector<AudioPlaybackTake> cur_takes;
        EditSequence cur_sequence;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(10), [&]() {
                return stop_requested_ || !pending_invalidates_.empty() ||
                       active_ != was_active;
            });

            if (stop_requested_) {
                pcm_cache_.clear();
                invalidate_cv_.notify_all();
                break;
            }

            if (!pending_invalidates_.empty()) {
                inv_paths.swap(pending_invalidates_);
            }

            cur_active = active_;
            cur_sequence_mode = sequence_mode_;
            cur_source_take_id = source_take_id_;
            cur_desired_playhead = desired_playhead_;
            cur_ui_seq = ui_update_seq_;
            cur_master_vol = master_volume_;
            cur_master_muted = master_muted_;
            if (cur_active) {
                cur_takes = takes_;
                cur_sequence = sequence_;
            }
        }

        if (!inv_paths.empty()) {
            for (const auto& inv_path : inv_paths) {
                if (inv_path.empty()) {
                    continue;
                }
                std::error_code ec;
                const auto inv_canon = std::filesystem::weakly_canonical(inv_path, ec);
                pcm_cache_.erase(
                    std::remove_if(pcm_cache_.begin(), pcm_cache_.end(),
                                   [&](const CachedPcm& entry) {
                                       if (entry.path == inv_path) {
                                           return true;
                                       }
                                       if (!ec) {
                                           std::error_code e2;
                                           return std::filesystem::weakly_canonical(entry.path, e2) ==
                                                  inv_canon;
                                       }
                                       return false;
                                   }),
                    pcm_cache_.end());
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                ++invalidate_gen_;
            }
            invalidate_cv_.notify_all();
        }

        if (!cur_active) {
            if (was_active) {
                wasapi.stop_and_flush();
                was_active = false;
            }
            playing_.store(false, std::memory_order_release);
            peak_left_.store(0.0F, std::memory_order_release);
            peak_right_.store(0.0F, std::memory_order_release);
            continue;
        }

        const auto now = std::chrono::steady_clock::now();
        if (cur_ui_seq != last_seen_ui_seq) {
            last_seen_ui_seq = cur_ui_seq;
            last_ui_arrival = now;
        }

        const bool mode_changed =
            (!was_active) ||
            (cur_sequence_mode != prev_sequence_mode) ||
            (!cur_sequence_mode && cur_source_take_id != prev_source_take_id);

        const auto elapsed_since_ui_us =
            std::chrono::duration_cast<std::chrono::microseconds>(now - last_ui_arrival).count();
        const Timestamp::rep expected_ui_us =
            cur_desired_playhead.count() + std::clamp<Timestamp::rep>(elapsed_since_ui_us, 0, 250'000);

        if (mode_changed) {
            worker_playhead_us = cur_desired_playhead.count();
            prev_sequence_mode = cur_sequence_mode;
            prev_source_take_id = cur_source_take_id;
            if (was_active) {
                wasapi.stop_and_flush();
            }
        } else if (std::llabs(worker_playhead_us - expected_ui_us) > kSeekSnapThresholdUs) {
            worker_playhead_us = expected_ui_us;
            wasapi.stop_and_flush();
        }
        was_active = true;

        std::string init_err;
        if (!wasapi.ensure_ready(init_err)) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = init_err;
            }
            playing_.store(false, std::memory_order_release);
            peak_left_.store(0.0F, std::memory_order_release);
            peak_right_.store(0.0F, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        std::unordered_map<std::string, std::filesystem::path> take_map;
        take_map.reserve(cur_takes.size());
        for (const auto& t : cur_takes) {
            take_map.emplace(t.take_id, t.mp4_path);
        }

        // Pre-warm audio PCM before starting stream so initial packet is non-blocking.
        auto lookup_pcm = [&](const std::string& take_id) -> const std::vector<std::int16_t>* {
            const auto it = take_map.find(take_id);
            if (it == take_map.end()) {
                return nullptr;
            }
            return get_or_decode_pcm(it->second);
        };

        std::uint32_t padding_frames = 0;
        HRESULT hr = wasapi.audio_client->GetCurrentPadding(&padding_frames);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            wasapi.reset();
            playing_.store(false, std::memory_order_release);
            peak_left_.store(0.0F, std::memory_order_release);
            peak_right_.store(0.0F, std::memory_order_release);
            continue;
        }
        if (FAILED(hr)) {
            wasapi.reset();
            playing_.store(false, std::memory_order_release);
            peak_left_.store(0.0F, std::memory_order_release);
            peak_right_.store(0.0F, std::memory_order_release);
            continue;
        }

        const std::uint32_t available_frames =
            (padding_frames < wasapi.buffer_frames)
                ? (wasapi.buffer_frames - padding_frames)
                : 0U;

        // Keep ~30-40ms ahead without letting latency bloat to 100ms.
        constexpr std::uint32_t kTargetQueuedFrames = 1920U;  // 40 ms @ 48 kHz
        const std::uint32_t max_feed =
            (padding_frames < kTargetQueuedFrames)
                ? std::min(available_frames, kTargetQueuedFrames - padding_frames)
                : 0U;

        if (max_feed > 0U) {
            const std::size_t frames_to_write = static_cast<std::size_t>(max_feed);
            if (cur_sequence_mode) {
                mix_timeline_pcm_window(
                    cur_sequence,
                    Timestamp{worker_playhead_us},
                    frames_to_write,
                    lookup_pcm,
                    cur_master_vol,
                    cur_master_muted,
                    mix_buffer);
            } else {
                mix_buffer.assign(frames_to_write * 2U, 0);
                if (!cur_master_muted && cur_master_vol > 0.0F && !cur_source_take_id.empty()) {
                    if (const auto* pcm = lookup_pcm(cur_source_take_id)) {
                        const float master_gain = std::clamp(cur_master_vol, 0.0F, 2.0F);
                        for (std::size_t f = 0; f < frames_to_write; ++f) {
                            const auto off_us = static_cast<Timestamp::rep>(std::llround(
                                (static_cast<double>(f) * 1'000'000.0) / static_cast<double>(kSampleRate)));
                            float l = 0.0F;
                            float r = 0.0F;
                            sample_pcm_48k_linear(*pcm, Timestamp{worker_playhead_us + off_us}, 1.0F, l, r);
                            mix_buffer[f * 2U] = clamp_int16(l * master_gain);
                            mix_buffer[f * 2U + 1U] = clamp_int16(r * master_gain);
                        }
                    }
                }
            }

            {
                const StereoPeakLevels inst = compute_stereo_peak_levels(mix_buffer);
                const float prev_l = peak_left_.load(std::memory_order_relaxed);
                const float prev_r = peak_right_.load(std::memory_order_relaxed);
                float next_l = std::max(inst.left, prev_l * 0.72F);
                float next_r = std::max(inst.right, prev_r * 0.72F);
                if (next_l < 0.002F) {
                    next_l = 0.0F;
                }
                if (next_r < 0.002F) {
                    next_r = 0.0F;
                }
                peak_left_.store(next_l, std::memory_order_release);
                peak_right_.store(next_r, std::memory_order_release);
            }

            BYTE* render_ptr = nullptr;
            hr = wasapi.render_client->GetBuffer(max_feed, &render_ptr);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                wasapi.reset();
                playing_.store(false, std::memory_order_release);
                peak_left_.store(0.0F, std::memory_order_release);
                peak_right_.store(0.0F, std::memory_order_release);
                continue;
            }
            if (SUCCEEDED(hr) && render_ptr != nullptr) {
                std::memcpy(render_ptr, mix_buffer.data(), frames_to_write * kChannels * sizeof(std::int16_t));
                (void)wasapi.render_client->ReleaseBuffer(max_feed, 0U);
                const auto advanced_us = static_cast<Timestamp::rep>(std::llround(
                    (static_cast<double>(frames_to_write) * 1'000'000.0) / static_cast<double>(kSampleRate)));
                worker_playhead_us += advanced_us;
            }
        }

        if (!wasapi.start_stream()) {
            wasapi.reset();
            playing_.store(false, std::memory_order_release);
            peak_left_.store(0.0F, std::memory_order_release);
            peak_right_.store(0.0F, std::memory_order_release);
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_.clear();
        }
        playing_.store(true, std::memory_order_release);
    }

    wasapi.reset();
    if (owns_com) {
        CoUninitialize();
    }
}

}  // namespace skyrim_cinema
