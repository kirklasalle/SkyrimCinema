#pragma once

#include "skyrim_cinema/scc_console.h"

#include <filesystem>
#include <string_view>

namespace skyrim_cinema
{
    [[nodiscard]] bool install_dx11_overlay(
        const std::filesystem::path& ini_path,
        const std::filesystem::path& profiles_dir,
        const std::filesystem::path& default_export_dir,
        const std::filesystem::path& default_takes_dir);

    /// Thread-safe hook called when SKSE finishes loading or starting a save.
    void notify_game_loaded_for_overlay() noexcept;

    /// Thread-safe bridge used by `console_hook` to dispatch `scc*` commands against `DirectorUI`.
    [[nodiscard]] SccResult dispatch_scc_from_console(std::string_view command_line);
} // namespace skyrim_cinema
