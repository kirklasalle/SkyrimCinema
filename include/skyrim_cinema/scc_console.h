#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace skyrim_cinema
{
    struct SccResult
    {
        bool recognized{false};
        bool ok{false};
        std::vector<std::string> lines{};
    };

    /// Pure abstract interface implemented by DirectorUI (and lightweight mocks in unit tests)
    /// so the `scc` console parser/dispatcher can be tested offline without ImGui or Skyrim.
    class ISccCommandTarget
    {
    public:
        virtual ~ISccCommandTarget() = default;

        [[nodiscard]] virtual SccResult scc_status() = 0;
        [[nodiscard]] virtual SccResult scc_set_panel_open(bool open) = 0;
        [[nodiscard]] virtual SccResult scc_set_hotkey(std::string_view which, std::string_view combo) = 0;
        [[nodiscard]] virtual SccResult scc_preflight(bool acknowledge) = 0;
        [[nodiscard]] virtual SccResult scc_rec_start(std::string_view mode, std::string_view label) = 0;
        [[nodiscard]] virtual SccResult scc_rec_stop() = 0;
        [[nodiscard]] virtual SccResult scc_rec_toggle_pause() = 0;
        [[nodiscard]] virtual SccResult scc_storage(std::string_view subcmd, double value_gb) = 0;
        [[nodiscard]] virtual SccResult scc_list_takes() = 0;
        [[nodiscard]] virtual SccResult scc_list_profiles() = 0;
        [[nodiscard]] virtual SccResult scc_select_profile(std::string_view name) = 0;
        [[nodiscard]] virtual SccResult scc_select_rig(std::string_view id_or_index) = 0;
        [[nodiscard]] virtual SccResult scc_set_fov(double fov_deg) = 0;
        [[nodiscard]] virtual SccResult scc_nle_play(double rate) = 0;
        [[nodiscard]] virtual SccResult scc_nle_pause() = 0;
        [[nodiscard]] virtual SccResult scc_nle_seek(double seconds) = 0;
        [[nodiscard]] virtual SccResult scc_nle_step(int frames) = 0;
        [[nodiscard]] virtual SccResult scc_nle_mark(std::string_view action) = 0;
        [[nodiscard]] virtual SccResult scc_nle_add_cut() = 0;
        [[nodiscard]] virtual SccResult scc_nle_undo() = 0;
        [[nodiscard]] virtual SccResult scc_nle_redo() = 0;
        [[nodiscard]] virtual SccResult scc_export_cfg(std::string_view key, std::string_view val) = 0;
        [[nodiscard]] virtual SccResult scc_export_trigger() = 0;
        [[nodiscard]] virtual SccResult scc_trace(std::string_view mode) = 0;
        [[nodiscard]] virtual SccResult scc_reload() = 0;
        [[nodiscard]] virtual SccResult scc_keys(std::string_view subcmd, std::string_view arg) = 0;
    };

    /// Returns true if the trimmed first token begins with `scc` (case-insensitive)
    /// and matches the `scc` command prefix convention.
    [[nodiscard]] bool is_scc_command_line(std::string_view command_line) noexcept;

    /// Parses and executes any `scc*` console command line against `target`.
    /// Unknown `scc*` verbs return `recognized=true, ok=false` with a friendly `scchelp` hint
    /// so typos never fall through to Papyrus/vanilla error spam.
    [[nodiscard]] SccResult execute_scc_command(
        std::string_view command_line,
        ISccCommandTarget& target);

    /// Returns formatted help lines for `scchelp [category]`.
    [[nodiscard]] SccResult format_scc_help(std::string_view category = {});
} // namespace skyrim_cinema
