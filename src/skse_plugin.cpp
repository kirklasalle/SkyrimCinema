#include "console_hook.h"
#include "dx11_overlay.h"

#include <SKSE/SKSE.h>

#include <ShlObj.h>
#include <spdlog/details/null_mutex.h>
#include <spdlog/sinks/base_sink.h>

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace
{
    constexpr REL::Version kSupportedRuntime{1, 7, 104, 0};
    constexpr REL::Version kPluginVersion{0, 1, 0, 0};
    constexpr char kPluginName[] = "SkyrimCinema";

    class Win32FileSink final : public spdlog::sinks::base_sink<std::mutex>
    {
    public:
        explicit Win32FileSink(const std::filesystem::path& path)
        {
            file_ = CreateFileW(
                path.c_str(),
                GENERIC_WRITE,
                FILE_SHARE_READ,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (file_ == INVALID_HANDLE_VALUE) {
                throw spdlog::spdlog_ex(
                    "Cannot open SkyrimCinema log file (Windows error " +
                    std::to_string(GetLastError()) + ")");
            }
        }

        ~Win32FileSink() override
        {
            if (file_ != INVALID_HANDLE_VALUE) {
                CloseHandle(file_);
                file_ = INVALID_HANDLE_VALUE;
            }
        }

        Win32FileSink(const Win32FileSink&) = delete;
        Win32FileSink& operator=(const Win32FileSink&) = delete;

    protected:
        void sink_it_(const spdlog::details::log_msg& msg) override
        {
            if (file_ == INVALID_HANDLE_VALUE) {
                return;
            }
            spdlog::memory_buf_t formatted;
            this->formatter_->format(msg, formatted);
            const char* data = formatted.data();
            std::size_t remaining = formatted.size();
            while (remaining > 0) {
                const auto chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1U << 20U));
                DWORD written = 0;
                if (!WriteFile(file_, data, chunk, &written, nullptr) || written == 0) {
                    break;
                }
                data += written;
                remaining -= written;
            }
        }

        void flush_() override
        {
            if (file_ != INVALID_HANDLE_VALUE) {
                FlushFileBuffers(file_);
            }
        }

    private:
        HANDLE file_{INVALID_HANDLE_VALUE};
    };

    std::filesystem::path executable_directory()
    {
        std::vector<wchar_t> buffer(MAX_PATH, L'\0');
        for (;;) {
            const DWORD copied = GetModuleFileNameW(
                nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (copied == 0) {
                return {};
            }
            if (copied < buffer.size() - 1) {
                return std::filesystem::path{std::wstring_view{buffer.data(), copied}}.parent_path();
            }
            if (buffer.size() >= 32768) {
                return {};
            }
            buffer.resize(buffer.size() * 2, L'\0');
        }
    }

    bool find_and_validate_address_library_v5(std::string& failure_reason)
    {
        const auto name = REL::Module::AddressLibraryFileName(kSupportedRuntime);
        std::vector<std::filesystem::path> candidates;
        if (const auto exe_dir = executable_directory(); !exe_dir.empty()) {
            candidates.push_back(exe_dir / "Data" / "SKSE" / "Plugins" / name);
            candidates.push_back(exe_dir / "Data" / "SKSE" / "Plugins" / "AddressLibV2" / name);
        }
        if (const auto cwd_candidate = REL::Module::FindAddressLibrary(); !cwd_candidate.empty()) {
            candidates.push_back(cwd_candidate);
        }

        std::error_code ec;
        std::filesystem::path found;
        for (const auto& candidate : candidates) {
            if (std::filesystem::is_regular_file(candidate, ec)) {
                found = candidate;
                break;
            }
        }
        if (found.empty()) {
            failure_reason = "Address Library V5 file '" + name + "' was not found.";
            return false;
        }

        std::ifstream stream(found, std::ios::binary | std::ios::ate);
        if (!stream.is_open()) {
            failure_reason = "Cannot open Address Library V5 file.";
            return false;
        }
        const auto size = stream.tellg();
        constexpr std::uint64_t kV5HeaderBytes = 96;
        if (size < static_cast<std::streamoff>(kV5HeaderBytes)) {
            failure_reason = "Address Library V5 file is smaller than its 96-byte header.";
            return false;
        }
        stream.seekg(0);

        std::int32_t format = 0;
        std::uint32_t version[4]{};
        char executable_name[64]{};
        std::uint32_t pointer_size = 0;
        std::uint32_t data_format = 0;
        std::uint32_t address_count = 0;
        stream.read(reinterpret_cast<char*>(&format), sizeof(format));
        stream.read(reinterpret_cast<char*>(version), sizeof(version));
        stream.read(executable_name, sizeof(executable_name));
        stream.read(reinterpret_cast<char*>(&pointer_size), sizeof(pointer_size));
        stream.read(reinterpret_cast<char*>(&data_format), sizeof(data_format));
        stream.read(reinterpret_cast<char*>(&address_count), sizeof(address_count));
        if (!stream) {
            failure_reason = "Failed to read Address Library V5 header.";
            return false;
        }

        if (format != REL::IDDatabase::kFormatV5) {
            failure_reason = "Unexpected Address Library format " + std::to_string(format) + " (expected 5).";
            return false;
        }
        if (version[0] != kSupportedRuntime[0] || version[1] != kSupportedRuntime[1] ||
            version[2] != kSupportedRuntime[2] || version[3] != kSupportedRuntime[3]) {
            failure_reason = "Address Library V5 version header does not match 1.7.104.0.";
            return false;
        }
        if (pointer_size != sizeof(std::uintptr_t) || data_format != 0 || address_count == 0) {
            failure_reason = "Address Library V5 header metadata is invalid.";
            return false;
        }
        const std::uint64_t expected_size =
            kV5HeaderBytes + static_cast<std::uint64_t>(address_count) * sizeof(std::uint32_t);
        if (static_cast<std::uint64_t>(size) != expected_size) {
            failure_reason = "Address Library V5 file size does not match header addressCount.";
            return false;
        }
        return true;
    }

    void on_skse_message(SKSE::MessagingInterface::Message* message)
    {
        try {
            if (message == nullptr) {
                SKSE::log::error("Received a null SKSE lifecycle message.");
                return;
            }

            switch (message->type) {
            case SKSE::MessagingInterface::kPostLoad:
                SKSE::log::info("Lifecycle: post-load.");
                break;
            case SKSE::MessagingInterface::kDataLoaded: {
                SKSE::log::info("Lifecycle: game data loaded.");
                const auto exe_dir = executable_directory();
                const auto plugins_dir = exe_dir / "Data" / "SKSE" / "Plugins";
                const auto ini_path = plugins_dir / "SkyrimCinema.ini";
                const auto profiles_dir = plugins_dir / "SkyrimCinema" / "profiles";
                std::filesystem::path export_dir = exe_dir / "SkyrimCinemaExports";
                std::filesystem::path takes_dir = exe_dir / "SkyrimCinemaTakes";
                PWSTR docs_path = nullptr;
                if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs_path)) &&
                    docs_path != nullptr) {
                    const auto base_docs =
                        std::filesystem::path{docs_path} / L"My Games" /
                        L"Skyrim Special Edition" / L"SkyrimCinema";
                    export_dir = base_docs / L"Exports";
                    takes_dir = base_docs / L"Takes";
                }
                CoTaskMemFree(docs_path);
                (void)skyrim_cinema::install_dx11_overlay(ini_path, profiles_dir, export_dir, takes_dir);
                (void)skyrim_cinema::install_console_hook();
                break;
            }
            case SKSE::MessagingInterface::kNewGame:
                SKSE::log::info("Lifecycle: new game.");
                break;
            case SKSE::MessagingInterface::kPostLoadGame:
                SKSE::log::info("Lifecycle: post-load-game notification received.");
                break;
            case SKSE::MessagingInterface::kSaveGame:
                SKSE::log::info("Lifecycle: save-game notification received.");
                break;
            default:
                break;
            }
        } catch (const std::exception& error) {
            OutputDebugStringA(("[SkyrimCinema] Exception in SKSE message handler: " +
                                std::string{error.what()} + "\n").c_str());
        } catch (...) {
            OutputDebugStringA("[SkyrimCinema] Unknown exception in SKSE message handler.\n");
        }
    }

    bool initialize_log()
    {
        try {
            const auto directory = SKSE::log::log_directory();
            if (!directory) {
                OutputDebugStringA("[SkyrimCinema] SKSE could not provide a log directory.\n");
                return false;
            }

            const auto path = *directory / (std::string{kPluginName} + ".log");
            auto sink = std::make_shared<Win32FileSink>(path);
            auto log = std::make_shared<spdlog::logger>("SkyrimCinema", std::move(sink));
            log->set_level(spdlog::level::trace);
            log->flush_on(spdlog::level::trace);
            spdlog::set_default_logger(std::move(log));
            return true;
        } catch (const std::exception& error) {
            OutputDebugStringA(("[SkyrimCinema] Log initialization failed: " +
                                std::string{error.what()} + "\n").c_str());
            return false;
        } catch (...) {
            OutputDebugStringA("[SkyrimCinema] Unknown error during log initialization.\n");
            return false;
        }
    }
}

extern "C" __declspec(dllexport) constinit auto SKSEPlugin_Version = []() {
    SKSE::PluginVersionData version;
    version.PluginVersion(kPluginVersion);
    version.PluginName(kPluginName);
    version.AuthorName("Skyrim Cinema");
    version.UsesAddressLibraryV5();
    version.UsesNoStructs();
    version.CompatibleVersions({kSupportedRuntime});
    return version;
}();

extern "C" __declspec(dllexport) bool SKSEAPI SKSEPlugin_Query(
    const SKSE::QueryInterface* skse,
    SKSE::PluginInfo* info)
{
    try {
        if (skse == nullptr || info == nullptr || skse->IsEditor()) {
            return false;
        }

        info->infoVersion = SKSE::PluginInfo::kVersion;
        info->name = kPluginName;
        info->version = kPluginVersion.pack();
        return skse->RuntimeVersion() == kSupportedRuntime;
    } catch (...) {
        return false;
    }
}

extern "C" __declspec(dllexport) bool SKSEAPI SKSEPlugin_Load(const SKSE::LoadInterface* skse)
{
    try {
        if (skse == nullptr) {
            OutputDebugStringA("[SkyrimCinema] SKSE supplied a null load interface.\n");
            return false;
        }

        if (!initialize_log()) {
            return false;
        }

        const auto runtime = skse->RuntimeVersion();
        if (runtime != kSupportedRuntime) {
            SKSE::log::error(
                "Unsupported Skyrim runtime {}. This build requires {}.",
                runtime.string("."),
                kSupportedRuntime.string("."));
            return false;
        }

        std::string address_library_error;
        if (!find_and_validate_address_library_v5(address_library_error)) {
            SKSE::log::error(
                "{} Runtime {}. The plugin will not load.",
                address_library_error,
                runtime.string("."));
            return false;
        }

        SKSE::Init(skse);
        const auto messaging = SKSE::GetMessagingInterface();
        if (messaging == nullptr || !messaging->RegisterListener(on_skse_message)) {
            SKSE::log::error("Could not register the logging-only SKSE lifecycle listener.");
            return false;
        }
        SKSE::log::info(
            "{} {} loaded on Skyrim runtime {} (process {}). Capture and playback are not implemented yet.",
            kPluginName,
            kPluginVersion.string("."),
            runtime.string("."),
            GetCurrentProcessId());
        return true;
    } catch (const std::exception& error) {
        OutputDebugStringA(("[SkyrimCinema] Unhandled exception in SKSEPlugin_Load: " +
                            std::string{error.what()} + "\n").c_str());
        return false;
    } catch (...) {
        OutputDebugStringA("[SkyrimCinema] Unknown exception in SKSEPlugin_Load.\n");
        return false;
    }
}
