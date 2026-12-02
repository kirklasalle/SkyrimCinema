#include "skyrim_cinema/audio_capture.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#elif _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000B
#elif NTDDI_VERSION < 0x0A00000B
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000B
#endif

#include <Windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace skyrim_cinema
{
    namespace
    {
        std::string format_hr(HRESULT hr)
        {
            char buf[32]{};
            std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned int>(hr));
            return std::string{buf};
        }

        class ProcessLoopbackHandler final
            : public IActivateAudioInterfaceCompletionHandler
            , public IAgileObject
        {
        public:
            explicit ProcessLoopbackHandler(HANDLE ready_event) noexcept
                : ready_event_(ready_event)
            {
            }

            // IUnknown
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv_object) override
            {
                if (ppv_object == nullptr) {
                    return E_POINTER;
                }
                *ppv_object = nullptr;
                if (riid == IID_IUnknown || riid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
                    *ppv_object = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
                    AddRef();
                    return S_OK;
                }
                if (riid == __uuidof(IAgileObject)) {
                    *ppv_object = static_cast<IAgileObject*>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            ULONG STDMETHODCALLTYPE AddRef() override
            {
                return ref_count_.fetch_add(1U, std::memory_order_relaxed) + 1U;
            }

            ULONG STDMETHODCALLTYPE Release() override
            {
                const ULONG remaining = ref_count_.fetch_sub(1U, std::memory_order_acq_rel) - 1U;
                if (remaining == 0U) {
                    delete this;
                }
                return remaining;
            }

            // IActivateAudioInterfaceCompletionHandler
            HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override
            {
                HRESULT hr = E_FAIL;
                ComPtr<IUnknown> unk;
                if (operation != nullptr) {
                    hr = operation->GetActivateResult(&activate_hr_, &unk);
                    if (SUCCEEDED(hr) && SUCCEEDED(activate_hr_) && unk) {
                        activate_hr_ = unk.As(&audio_client_);
                    } else if (FAILED(hr)) {
                        activate_hr_ = hr;
                    }
                }
                if (ready_event_ != nullptr) {
                    SetEvent(ready_event_);
                }
                return S_OK;
            }

            [[nodiscard]] HRESULT activate_hr() const noexcept { return activate_hr_; }
            [[nodiscard]] ComPtr<IAudioClient> audio_client() const noexcept { return audio_client_; }

        private:
            ~ProcessLoopbackHandler()
            {
                if (ready_event_ != nullptr) {
                    CloseHandle(ready_event_);
                    ready_event_ = nullptr;
                }
            }

            std::atomic<ULONG> ref_count_{1U};
            HANDLE ready_event_{nullptr};
            HRESULT activate_hr_{E_FAIL};
            ComPtr<IAudioClient> audio_client_;
        };
    } // namespace

    GameAudioCapture::~GameAudioCapture()
    {
        stop();
    }

    bool GameAudioCapture::start(std::uint32_t target_pid, PcmCallback callback, std::string* out_error)
    {
        stop();

        const std::uint32_t pid = (target_pid != 0U) ? target_pid : static_cast<std::uint32_t>(GetCurrentProcessId());
        if (!callback) {
            if (out_error) {
                *out_error = "Missing PCM callback.";
            }
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_.clear();
        }
        paused_.store(false);
        stop_requested_.store(false);
        init_done_.store(false);
        init_ok_.store(false);
        frames_captured_.store(0ULL);
        active_.store(true);

        worker_ = std::thread(&GameAudioCapture::worker_main, this, pid, std::move(callback));

        while (!init_done_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }

        const bool ok = init_ok_.load();
        if (!ok) {
            stop();
            if (out_error) {
                *out_error = last_error();
            }
            return false;
        }
        return true;
    }

    void GameAudioCapture::stop() noexcept
    {
        stop_requested_.store(true);
        if (worker_.joinable()) {
            worker_.join();
        }
        active_.store(false);
        paused_.store(false);
    }

    std::string GameAudioCapture::last_error() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return last_error_;
    }

    void GameAudioCapture::worker_main(std::uint32_t target_pid, PcmCallback callback)
    {
        const HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool com_init = (chr == S_OK || chr == S_FALSE);

        auto fail_init = [&](std::string msg) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = std::move(msg);
            }
            init_ok_.store(false);
            init_done_.store(true);
            active_.store(false);
            if (com_init) {
                CoUninitialize();
            }
        };

        HANDLE ready_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ready_event == nullptr) {
            fail_init("CreateEventW failed for WASAPI loopback.");
            return;
        }

        AUDIOCLIENT_ACTIVATION_PARAMS params{};
        params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        params.ProcessLoopbackParams.TargetProcessId = target_pid;
        params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

        PROPVARIANT activate_params{};
        activate_params.vt = VT_BLOB;
        activate_params.blob.cbSize = sizeof(params);
        activate_params.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

        ComPtr<ProcessLoopbackHandler> handler;
        handler.Attach(new ProcessLoopbackHandler(ready_event));
        ComPtr<IActivateAudioInterfaceAsyncOperation> async_op;

        HRESULT hr = ActivateAudioInterfaceAsync(
            VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
            __uuidof(IAudioClient),
            &activate_params,
            handler.Get(),
            &async_op);
        if (FAILED(hr)) {
            fail_init("ActivateAudioInterfaceAsync failed (" + format_hr(hr) + "). Requires Windows 10 2004+ / Win 11.");
            return;
        }

        const DWORD wait_rc = WaitForSingleObject(ready_event, 5000);
        if (wait_rc != WAIT_OBJECT_0) {
            fail_init("Process loopback activation timed out.");
            return;
        }

        if (FAILED(handler->activate_hr()) || !handler->audio_client()) {
            fail_init("Process loopback activation failed (" + format_hr(handler->activate_hr()) + ").");
            return;
        }

        ComPtr<IAudioClient> audio_client = handler->audio_client();

        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = kChannels;
        format.nSamplesPerSec = kSampleRate;
        format.wBitsPerSample = kBitsPerSample;
        format.nBlockAlign = static_cast<WORD>((kChannels * kBitsPerSample) / 8U);
        format.nAvgBytesPerSec = kSampleRate * format.nBlockAlign;
        format.cbSize = 0;

        constexpr DWORD kStreamFlags =
            AUDCLNT_STREAMFLAGS_LOOPBACK |
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        constexpr REFERENCE_TIME kBufferDurationHns = 1'000'000LL; // 100 ms

        hr = audio_client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            kStreamFlags,
            kBufferDurationHns,
            0,
            &format,
            nullptr);
        if (FAILED(hr)) {
            fail_init("IAudioClient::Initialize failed (" + format_hr(hr) + ").");
            return;
        }

        ComPtr<IAudioCaptureClient> capture_client;
        hr = audio_client->GetService(__uuidof(IAudioCaptureClient), &capture_client);
        if (FAILED(hr) || !capture_client) {
            fail_init("IAudioCaptureClient GetService failed (" + format_hr(hr) + ").");
            return;
        }

        hr = audio_client->Start();
        if (FAILED(hr)) {
            fail_init("IAudioClient::Start failed (" + format_hr(hr) + ").");
            return;
        }

        init_ok_.store(true);
        init_done_.store(true);

        std::vector<std::int16_t> silence_buf;
        while (!stop_requested_.load()) {
            UINT32 next_packet_frames = 0;
            hr = capture_client->GetNextPacketSize(&next_packet_frames);
            if (FAILED(hr)) {
                break;
            }
            if (next_packet_frames == 0U) {
                std::this_thread::sleep_for(std::chrono::milliseconds{10});
                continue;
            }

            while (next_packet_frames > 0U && !stop_requested_.load()) {
                BYTE* data = nullptr;
                UINT32 frames_available = 0;
                DWORD flags = 0;
                hr = capture_client->GetBuffer(&data, &frames_available, &flags, nullptr, nullptr);
                if (FAILED(hr)) {
                    break;
                }

                if (frames_available > 0U && !paused_.load()) {
                    const std::size_t sample_count = static_cast<std::size_t>(frames_available) * kChannels;
                    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr) {
                        silence_buf.assign(sample_count, 0);
                        callback(silence_buf.data(), frames_available);
                    } else {
                        callback(reinterpret_cast<const std::int16_t*>(data), frames_available);
                    }
                    frames_captured_.fetch_add(frames_available, std::memory_order_relaxed);
                }

                (void)capture_client->ReleaseBuffer(frames_available);
                if (FAILED(capture_client->GetNextPacketSize(&next_packet_frames))) {
                    next_packet_frames = 0U;
                }
            }
        }

        (void)audio_client->Stop();
        capture_client.Reset();
        audio_client.Reset();
        active_.store(false);
        if (com_init) {
            CoUninitialize();
        }
    }
} // namespace skyrim_cinema
