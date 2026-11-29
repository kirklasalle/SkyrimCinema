#include <Windows.h>
#include <ShlObj.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    void write_new_file(const std::filesystem::path& path, std::string_view contents)
    {
        const auto file = CreateFileW(
            path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("Cannot create probe file: Windows error " +
                                     std::to_string(GetLastError()));
        }

        DWORD error = ERROR_SUCCESS;
        std::size_t total_written = 0;
        while (total_written < contents.size()) {
            const auto remaining = contents.size() - total_written;
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1U << 20U));
            DWORD written = 0;
            if (!WriteFile(file, contents.data() + total_written, chunk, &written, nullptr)) {
                error = GetLastError();
                break;
            }
            if (written == 0) {
                error = ERROR_WRITE_FAULT;
                break;
            }
            total_written += written;
        }
        if (error == ERROR_SUCCESS && !FlushFileBuffers(file)) {
            error = GetLastError();
        }
        if (!CloseHandle(file) && error == ERROR_SUCCESS) {
            error = GetLastError();
        }
        if (error != ERROR_SUCCESS) {
            throw std::runtime_error("Cannot write probe file: Windows error " +
                                     std::to_string(error));
        }
    }

    std::filesystem::path documents_directory()
    {
        PWSTR path = nullptr;
        const auto result = SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &path);
        if (FAILED(result)) {
            CoTaskMemFree(path);
            throw std::runtime_error("Cannot resolve the Documents directory.");
        }
        const std::filesystem::path documents{path};
        CoTaskMemFree(path);
        return documents / L"My Games" / L"Skyrim Special Edition";
    }
}

int wmain(int argc, wchar_t* argv[])
{
    try {
        if (argc != 3) {
            throw std::runtime_error("Usage: cinema_isolation_probe GAME_DIRECTORY REPORT_FILE");
        }
        const std::filesystem::path game{argv[1]};
        const std::filesystem::path report{argv[2]};
        if (!game.is_absolute() || !report.is_absolute() || std::filesystem::exists(report)) {
            throw std::runtime_error("Use absolute paths and a report file that does not exist.");
        }
        if (GetModuleHandleW(L"usvfs_x64.dll") == nullptr) {
            throw std::runtime_error("MO2 USVFS virtualization is not loaded in this process; no marker was written.");
        }

        const auto documents = documents_directory();
        const auto ini = documents / L"Skyrim.ini";
        if (GetPrivateProfileIntW(L"General", L"SCBootstrapProfile", 0, ini.c_str()) != 1) {
            throw std::runtime_error("Profile INI redirection is not active; no marker was written.");
        }

        const auto custom_ini = documents / L"SkyrimCustom.ini";
        wchar_t save_path[MAX_PATH]{};
        GetPrivateProfileStringW(
            L"General", L"sLocalSavePath", L"", save_path, MAX_PATH, custom_ini.c_str());
        const std::wstring_view save_directory{save_path};
        if (save_directory != L"__MO_Saves\\" && save_directory != L"__MOProfileSave__\\") {
            throw std::runtime_error("The profile-local save-path setting is missing or unsupported.");
        }

        const auto plugins = game / L"Data" / L"SKSE" / L"Plugins";
        std::size_t plugin_count = 0;
        for (const auto& entry : std::filesystem::directory_iterator{plugins}) {
            if (entry.is_regular_file() && _wcsicmp(entry.path().extension().c_str(), L".dll") == 0) {
                ++plugin_count;
                if (_wcsicmp(entry.path().filename().c_str(), L"SkyrimCinema.dll") != 0) {
                    throw std::runtime_error("An unrelated SKSE plugin is visible.");
                }
            }
        }
        if (plugin_count != 1 ||
            !std::filesystem::is_regular_file(plugins / L"versionlib-1-7-104-0.bin")) {
            throw std::runtime_error("The bootstrap DLL or matching Address Library is missing.");
        }

        const auto token = std::to_string(GetCurrentProcessId()) + "-" +
                           std::to_string(GetTickCount64());
        const auto marker = documents / save_path / L"SkyrimCinema-isolation-probe.txt";
        write_new_file(marker, token);
        try {
            write_new_file(report,
                "ini_redirect=1\nusvfs_loaded=1\nonly_cinema_plugin=1\naddress_library_visible=1\ntoken=" + token +
                "\nstatus=Verify physical save mapping outside MO2; this is not a game-load result.\n");
        } catch (...) {
            DeleteFileW(marker.c_str());
            throw;
        }
        std::cout << "Virtual checks passed. Verify the physical save marker outside MO2.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Cinema isolation probe failed: " << error.what() << '\n';
        return 1;
    }
}
