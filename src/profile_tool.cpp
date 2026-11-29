#include "skyrim_cinema/camera_profiles.h"

#include <Windows.h>

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    std::string wide_to_utf8(std::wstring_view input)
    {
        if (input.empty()) {
            return {};
        }
        const int needed = WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0) {
            throw std::runtime_error("Command-line argument contains invalid UTF-16 text.");
        }
        std::string utf8(static_cast<std::size_t>(needed), '\0');
        if (WideCharToMultiByte(
                CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()),
                utf8.data(), needed, nullptr, nullptr) <= 0) {
            throw std::runtime_error("Failed to convert command-line argument to UTF-8.");
        }
        return utf8;
    }

    std::string path_to_utf8(const std::filesystem::path& path)
    {
        return wide_to_utf8(path.native());
    }
}

int wmain(int argc, wchar_t* argv[])
{
    using namespace skyrim_cinema;
    try {
        if (argc == 2 && std::wstring_view{argv[1]} == L"list") {
            for (const auto& profile : builtin_profiles()) {
                std::cout << profile.id << ": " << profile.name << '\n';
            }
            return 0;
        }
        if (argc == 3 && std::wstring_view{argv[1]} == L"export-builtins") {
            const std::filesystem::path directory{argv[2]};
            std::filesystem::create_directories(directory);
            for (const auto& profile : builtin_profiles()) {
                const auto path = directory / (profile.id + ".json");
                if (std::filesystem::exists(path)) {
                    throw std::runtime_error("Refusing to overwrite existing profile: " + path_to_utf8(path));
                }
            }
            std::vector<std::filesystem::path> created;
            try {
                for (const auto& profile : builtin_profiles()) {
                    const auto path = directory / (profile.id + ".json");
                    save_profile(profile, path, SaveMode::create_new);
                    created.push_back(path);
                }
            } catch (...) {
                std::error_code ec;
                for (const auto& partial : created) {
                    std::filesystem::remove(partial, ec);
                }
                throw;
            }
            std::cout << "Exported six built-in templates.\n";
            return 0;
        }
        if (argc == 3 && std::wstring_view{argv[1]} == L"validate") {
            const auto profile = load_profile(std::filesystem::path{argv[2]});
            std::cout << "Valid profile: " << profile.name << " (" << profile.rigs.size() << " rigs)\n";
            return 0;
        }
        if (argc == 6 && std::wstring_view{argv[1]} == L"copy") {
            const std::filesystem::path output{argv[5]};
            if (std::filesystem::exists(output)) {
                throw std::runtime_error("Refusing to overwrite existing profile: " + path_to_utf8(output));
            }
            const auto profile = custom_copy(
                load_profile(std::filesystem::path{argv[2]}),
                wide_to_utf8(argv[3]),
                wide_to_utf8(argv[4]));
            save_profile(profile, output, SaveMode::create_new);
            std::cout << "Custom profile saved: " << path_to_utf8(output) << '\n';
            return 0;
        }
        std::cerr << "Usage:\n"
            "  cinema_profiles list\n"
            "  cinema_profiles export-builtins DIRECTORY\n"
            "  cinema_profiles validate FILE\n"
            "  cinema_profiles copy SOURCE NEW_ID NEW_NAME OUTPUT\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Profile error: " << error.what() << '\n';
        return 1;
    }
}
