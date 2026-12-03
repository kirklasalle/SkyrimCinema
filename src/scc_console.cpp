#include "skyrim_cinema/scc_console.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <optional>
#include <sstream>

namespace skyrim_cinema
{
    namespace
    {
        [[nodiscard]] std::string to_lower_ascii(std::string_view input)
        {
            std::string out(input);
            std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            return out;
        }

        [[nodiscard]] std::vector<std::string> tokenize_command_line(std::string_view command_line)
        {
            std::vector<std::string> tokens;
            std::string current;
            bool in_quotes = false;
            bool token_started = false;

            for (const char ch : command_line) {
                if (ch == '"') {
                    in_quotes = !in_quotes;
                    token_started = true;
                    continue;
                }
                if (!in_quotes && std::isspace(static_cast<unsigned char>(ch)) != 0) {
                    if (token_started) {
                        tokens.push_back(std::move(current));
                        current.clear();
                        token_started = false;
                    }
                    continue;
                }
                current.push_back(ch);
                token_started = true;
            }
            if (token_started) {
                tokens.push_back(std::move(current));
            }
            return tokens;
        }

        [[nodiscard]] std::string join_args(
            const std::vector<std::string>& tokens,
            std::size_t start_index)
        {
            std::string joined;
            for (std::size_t i = start_index; i < tokens.size(); ++i) {
                if (!joined.empty()) {
                    joined.push_back(' ');
                }
                joined += tokens[i];
            }
            return joined;
        }

        [[nodiscard]] std::optional<double> parse_double_strict(std::string_view text)
        {
            if (text.empty()) {
                return std::nullopt;
            }
            std::string copy{text};
            char* end_ptr = nullptr;
            const double val = std::strtod(copy.c_str(), &end_ptr);
            if (end_ptr == copy.c_str() || *end_ptr != '\0' || !std::isfinite(val)) {
                return std::nullopt;
            }
            return val;
        }

        [[nodiscard]] std::optional<int> parse_int_strict(std::string_view text)
        {
            if (text.empty()) {
                return std::nullopt;
            }
            int value = 0;
            const char* begin = text.data();
            const char* end = text.data() + text.size();
            const auto [ptr, ec] = std::from_chars(begin, end, value);
            if (ec != std::errc{} || ptr != end) {
                return std::nullopt;
            }
            return value;
        }

        struct HelpEntry
        {
            const char* category;
            const char* syntax;
            const char* summary;
        };

        constexpr std::array<HelpEntry, 28> kHelpEntries = {{
            {"panel", "scchelp [category]", "Show SCC commands (panel|record|storage|camera|nle|export|diag)"},
            {"panel", "sccstatus", "Show panel, capture clock, storage, profile, rig, and NLE state"},
            {"panel", "sccopen", "Open Director overlay panel"},
            {"panel", "sccclose", "Close Director overlay panel"},
            {"panel", "scchotkey <toggle|recstart|recstop|recpause> <combo>", "Rebind hotkey (e.g. Shift+F8) and save INI"},
            {"panel", "scckeys [check <combo> | preset <fkeys|numpad> | diag | reset]", "Inspect hotkeys, diagnose ControlMap, or force-reset controls (alias: sccreset)"},
            {"record", "sccpreflight [ack]", "Run capture preflight check (pass 'ack' to acknowledge scope)"},
            {"record", "sccrec [timed|rolling] [label]", "Start recording a new take (respects storage cap)"},
            {"record", "sccstop", "Stop active take and save take manifest"},
            {"record", "sccpause", "Pause or resume active take recording"},
            {"storage", "sccstorage [cap <gb>] [reserve <gb>]", "Inspect or configure recording cap & disk reserve"},
            {"storage", "scctakes", "List recorded takes and disk footprint"},
            {"camera", "sccprofiles", "List loaded camera profiles"},
            {"camera", "sccprofile <name>", "Select camera profile by exact name"},
            {"camera", "sccrig <id|index>", "Select camera rig in active profile (1-based index or ID)"},
            {"camera", "sccfov <deg>", "Override active rig FOV (20..120 deg)"},
            {"nle", "sccplay [rate]", "Play/shuttle NLE timeline (-8..-1 or 1..8, default 1)"},
            {"nle", "sccpauseedit", "Pause NLE timeline transport (K)"},
            {"nle", "sccseek <seconds>", "Seek NLE playhead to timestamp in seconds"},
            {"nle", "sccstep <frames>", "Step NLE playhead by +/- frame delta"},
            {"nle", "sccmark <in|out|clear>", "Set or clear NLE In/Out mark points"},
            {"nle", "scccut", "Append clip from marked range (or +5s) to sequence"},
            {"nle", "sccundo", "Undo last NLE timeline edit"},
            {"nle", "sccredo", "Redo last undone NLE timeline edit"},
            {"export", "sccexportcfg <format|preset|res|fps|audio> <val>", "Update export preset, format, resolution, fps, or audio"},
            {"export", "sccexport", "Inspect or trigger sequence export status"},
            {"diag", "scctrace <on|off|status>", "Toggle verbose trace diagnostics and persist INI"},
            {"diag", "sccreload", "Reload INI settings, camera profiles, and take library"},
        }};
    } // namespace

    bool is_scc_command_line(std::string_view command_line) noexcept
    {
        std::size_t pos = 0;
        while (pos < command_line.size() &&
               std::isspace(static_cast<unsigned char>(command_line[pos])) != 0) {
            ++pos;
        }
        if (command_line.size() - pos < 3) {
            return false;
        }
        const auto c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(command_line[pos])));
        const auto c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(command_line[pos + 1])));
        const auto c2 = static_cast<char>(std::tolower(static_cast<unsigned char>(command_line[pos + 2])));
        if (c0 != 's' || c1 != 'c' || c2 != 'c') {
            return false;
        }
        if (command_line.size() - pos == 3) {
            return true;
        }
        const unsigned char c3 = static_cast<unsigned char>(command_line[pos + 3]);
        return std::isspace(c3) != 0 || std::isalnum(c3) != 0 || c3 == '_' || c3 == '-';
    }

    SccResult format_scc_help(std::string_view category)
    {
        SccResult result;
        result.recognized = true;
        result.ok = true;

        const std::string cat = to_lower_ascii(category);
        if (cat.empty() || cat == "all") {
            result.lines.emplace_back("Skyrim Cinema Console (scc*) - 28 commands:");
            for (const auto& entry : kHelpEntries) {
                result.lines.emplace_back(
                    std::string{"  ["} + entry.category + "] " + entry.syntax + " - " + entry.summary);
            }
            return result;
        }

        bool any = false;
        for (const auto& entry : kHelpEntries) {
            if (cat == entry.category) {
                if (!any) {
                    result.lines.emplace_back("Skyrim Cinema Console [" + cat + "]:");
                    any = true;
                }
                result.lines.emplace_back(std::string{"  "} + entry.syntax + " - " + entry.summary);
            }
        }
        if (!any) {
            result.ok = false;
            result.lines.emplace_back(
                "[scc] Unknown category '" + std::string{category} +
                "'. Valid: all, panel, record, storage, camera, nle, export, diag.");
        }
        return result;
    }

    SccResult execute_scc_command(std::string_view command_line, ISccCommandTarget& target)
    {
        const auto tokens = tokenize_command_line(command_line);
        if (tokens.empty()) {
            return {};
        }

        const std::string verb = to_lower_ascii(tokens[0]);
        if (verb.rfind("scc", 0) != 0) {
            return {};
        }

        auto usage_error = [](std::string msg) {
            SccResult res;
            res.recognized = true;
            res.ok = false;
            res.lines.push_back(std::move(msg));
            return res;
        };

        if (verb == "scchelp" || verb == "scc") {
            return format_scc_help(tokens.size() >= 2 ? tokens[1] : std::string_view{});
        }
        if (verb == "sccstatus") {
            return target.scc_status();
        }
        if (verb == "sccopen") {
            return target.scc_set_panel_open(true);
        }
        if (verb == "sccclose") {
            return target.scc_set_panel_open(false);
        }
        if (verb == "scchotkey") {
            if (tokens.size() < 3) {
                return usage_error("[scc] Usage: scchotkey <toggle|recstart|recstop|recpause> <combo>");
            }
            return target.scc_set_hotkey(tokens[1], join_args(tokens, 2));
        }
        if (verb == "scckeys") {
            if (tokens.size() == 1) {
                return target.scc_keys("status", {});
            }
            const std::string sub = to_lower_ascii(tokens[1]);
            if (sub == "check") {
                if (tokens.size() < 3) {
                    return usage_error("[scc] Usage: scckeys check <combo>");
                }
                return target.scc_keys("check", join_args(tokens, 2));
            }
            if (sub == "preset") {
                if (tokens.size() < 3) {
                    return usage_error("[scc] Usage: scckeys preset <fkeys|numpad>");
                }
                return target.scc_keys("preset", to_lower_ascii(tokens[2]));
            }
            if (sub == "diag") {
                return target.scc_keys("diag", {});
            }
            if (sub == "reset") {
                return target.scc_keys("reset", {});
            }
            return usage_error("[scc] Usage: scckeys [check <combo> | preset <fkeys|numpad> | diag | reset]");
        }
        if (verb == "sccreset") {
            return target.scc_keys("reset", {});
        }
        if (verb == "sccpreflight") {
            bool ack = false;
            if (tokens.size() >= 2) {
                const std::string arg = to_lower_ascii(tokens[1]);
                ack = (arg == "ack" || arg == "1" || arg == "true");
            }
            return target.scc_preflight(ack);
        }
        if (verb == "sccrec") {
            std::string_view mode = "timed";
            std::size_t label_start = 1;
            if (tokens.size() >= 2) {
                const std::string first = to_lower_ascii(tokens[1]);
                if (first == "timed" || first == "rolling") {
                    mode = (first == "rolling") ? "rolling" : "timed";
                    label_start = 2;
                }
            }
            const std::string label =
                tokens.size() > label_start ? join_args(tokens, label_start) : std::string{};
            return target.scc_rec_start(mode, label);
        }
        if (verb == "sccstop") {
            return target.scc_rec_stop();
        }
        if (verb == "sccpause") {
            return target.scc_rec_toggle_pause();
        }
        if (verb == "sccstorage") {
            if (tokens.size() == 1) {
                return target.scc_storage("status", 0.0);
            }
            const std::string sub = to_lower_ascii(tokens[1]);
            if (sub == "status") {
                return target.scc_storage("status", 0.0);
            }
            if (tokens.size() < 3) {
                return usage_error("[scc] Usage: sccstorage [cap <gb>] [reserve <gb>]");
            }
            const auto gb = parse_double_strict(tokens[2]);
            if (!gb.has_value()) {
                return usage_error("[scc] Invalid GB value '" + tokens[2] + "'.");
            }
            return target.scc_storage(sub, *gb);
        }
        if (verb == "scctakes") {
            return target.scc_list_takes();
        }
        if (verb == "sccprofiles") {
            return target.scc_list_profiles();
        }
        if (verb == "sccprofile") {
            if (tokens.size() < 2) {
                return usage_error("[scc] Usage: sccprofile <name>");
            }
            return target.scc_select_profile(join_args(tokens, 1));
        }
        if (verb == "sccrig") {
            if (tokens.size() < 2) {
                return usage_error("[scc] Usage: sccrig <id|index>");
            }
            return target.scc_select_rig(tokens[1]);
        }
        if (verb == "sccfov") {
            if (tokens.size() < 2) {
                return usage_error("[scc] Usage: sccfov <deg>");
            }
            const auto deg = parse_double_strict(tokens[1]);
            if (!deg.has_value()) {
                return usage_error("[scc] Invalid FOV '" + tokens[1] + "'.");
            }
            return target.scc_set_fov(*deg);
        }
        if (verb == "sccplay") {
            double rate = 1.0;
            if (tokens.size() >= 2) {
                const auto parsed = parse_double_strict(tokens[1]);
                if (!parsed.has_value()) {
                    return usage_error("[scc] Invalid playback rate '" + tokens[1] + "'.");
                }
                rate = *parsed;
            }
            return target.scc_nle_play(rate);
        }
        if (verb == "sccpauseedit") {
            return target.scc_nle_pause();
        }
        if (verb == "sccseek") {
            if (tokens.size() < 2) {
                return usage_error("[scc] Usage: sccseek <seconds>");
            }
            const auto secs = parse_double_strict(tokens[1]);
            if (!secs.has_value()) {
                return usage_error("[scc] Invalid timestamp '" + tokens[1] + "'.");
            }
            return target.scc_nle_seek(*secs);
        }
        if (verb == "sccstep") {
            if (tokens.size() < 2) {
                return usage_error("[scc] Usage: sccstep <frames>");
            }
            const auto frames = parse_int_strict(tokens[1]);
            if (!frames.has_value()) {
                return usage_error("[scc] Invalid integer frame delta '" + tokens[1] + "'.");
            }
            return target.scc_nle_step(*frames);
        }
        if (verb == "sccmark") {
            if (tokens.size() < 2) {
                return usage_error("[scc] Usage: sccmark <in|out|clear>");
            }
            return target.scc_nle_mark(to_lower_ascii(tokens[1]));
        }
        if (verb == "scccut") {
            return target.scc_nle_add_cut();
        }
        if (verb == "sccundo") {
            return target.scc_nle_undo();
        }
        if (verb == "sccredo") {
            return target.scc_nle_redo();
        }
        if (verb == "sccexportcfg") {
            if (tokens.size() < 3) {
                return usage_error("[scc] Usage: sccexportcfg <format|preset|res|fps|audio> <val>");
            }
            return target.scc_export_cfg(to_lower_ascii(tokens[1]), tokens[2]);
        }
        if (verb == "sccexport") {
            return target.scc_export_trigger();
        }
        if (verb == "scctrace") {
            const std::string mode = tokens.size() >= 2 ? to_lower_ascii(tokens[1]) : std::string{"status"};
            return target.scc_trace(mode);
        }
        if (verb == "sccreload") {
            return target.scc_reload();
        }

        return usage_error(
            "[scc] Unknown Skyrim Cinema command '" + tokens[0] +
            "'. Type 'scchelp' to list all 28 commands.");
    }
} // namespace skyrim_cinema
