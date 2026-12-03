#include "skyrim_cinema/hotkey_config.h"

#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace skyrim_cinema
{
    namespace
    {
        std::string trim(std::string_view input)
        {
            std::size_t start = 0;
            while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
                ++start;
            }
            std::size_t end = input.size();
            while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
                --end;
            }
            return std::string{input.substr(start, end - start)};
        }

        std::string to_lower(std::string_view input)
        {
            std::string out(input);
            for (char& ch : out) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return out;
        }

        std::string key_name_for_vk(std::uint32_t vk)
        {
            if (vk >= 0x70 && vk <= 0x7B) {
                return "F" + std::to_string(vk - 0x70 + 1);
            }
            if (vk >= 0x41 && vk <= 0x5A) {
                return std::string(1, static_cast<char>(vk));
            }
            if (vk >= 0x30 && vk <= 0x39) {
                return std::string(1, static_cast<char>(vk));
            }
            if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
                return "NumPad" + std::to_string(vk - VK_NUMPAD0);
            }
            switch (vk) {
            case VK_MULTIPLY:
                return "NumPad*";
            case VK_ADD:
                return "NumPad+";
            case VK_SUBTRACT:
                return "NumPad-";
            case VK_DIVIDE:
                return "NumPad/";
            case VK_INSERT:
                return "Insert";
            case VK_HOME:
                return "Home";
            case VK_END:
                return "End";
            case VK_PRIOR:
                return "PageUp";
            case VK_NEXT:
                return "PageDown";
            case VK_PAUSE:
                return "Pause";
            case VK_OEM_3:
                return "Tilde";
            default:
                return {};
            }
        }

        std::uint32_t vk_for_key_name(std::string_view token)
        {
            const std::string lower = to_lower(token);
            if (lower.size() == 1) {
                const char ch = lower[0];
                if (ch >= 'a' && ch <= 'z') {
                    return static_cast<std::uint32_t>('A' + (ch - 'a'));
                }
                if (ch >= '0' && ch <= '9') {
                    return static_cast<std::uint32_t>(ch);
                }
            }
            if (lower.size() >= 2 && lower.size() <= 3 && lower[0] == 'f') {
                int fn = 0;
                for (std::size_t i = 1; i < lower.size(); ++i) {
                    if (lower[i] < '0' || lower[i] > '9') {
                        fn = -1;
                        break;
                    }
                    fn = fn * 10 + (lower[i] - '0');
                }
                if (fn >= 1 && fn <= 12) {
                    return static_cast<std::uint32_t>(VK_F1 + (fn - 1));
                }
            }
            auto check_numpad_digit = [&](std::string_view prefix) -> std::uint32_t {
                if (lower.size() == prefix.size() + 1 && lower.rfind(prefix, 0) == 0) {
                    const char d = lower[prefix.size()];
                    if (d >= '0' && d <= '9') {
                        return static_cast<std::uint32_t>(VK_NUMPAD0 + (d - '0'));
                    }
                }
                return 0;
            };
            if (const auto np = check_numpad_digit("numpad")) {
                return np;
            }
            if (const auto np = check_numpad_digit("num")) {
                return np;
            }
            if (const auto np = check_numpad_digit("np")) {
                return np;
            }
            if (lower == "numpad*" || lower == "nummul" || lower == "num*") {
                return VK_MULTIPLY;
            }
            if (lower == "numpad+" || lower == "numadd" || lower == "num+") {
                return VK_ADD;
            }
            if (lower == "numpad-" || lower == "numsub" || lower == "num-") {
                return VK_SUBTRACT;
            }
            if (lower == "numpad/" || lower == "numdiv" || lower == "num/") {
                return VK_DIVIDE;
            }
            if (lower == "insert" || lower == "ins") {
                return VK_INSERT;
            }
            if (lower == "home") {
                return VK_HOME;
            }
            if (lower == "end") {
                return VK_END;
            }
            if (lower == "pageup" || lower == "pgup") {
                return VK_PRIOR;
            }
            if (lower == "pagedown" || lower == "pgdn") {
                return VK_NEXT;
            }
            if (lower == "pause") {
                return VK_PAUSE;
            }
            if (lower == "tilde" || lower == "grave" || lower == "`") {
                return VK_OEM_3;
            }
            return 0;
        }

        std::string random_hex_u64()
        {
            std::uint64_t value = 0;
            if (BCryptGenRandom(
                    nullptr,
                    reinterpret_cast<PUCHAR>(&value),
                    static_cast<ULONG>(sizeof(value)),
                    BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
                throw std::runtime_error("Cannot generate secure temporary INI filename.");
            }
            static constexpr char kHex[] = "0123456789abcdef";
            std::string hex(16, '0');
            for (std::size_t index = 0; index < 16; ++index) {
                hex[15 - index] = kHex[(value >> (index * 4)) & 0xF];
            }
            return hex;
        }

        void atomic_write_text(const std::filesystem::path& path, const std::string& contents)
        {
            if (path.has_parent_path()) {
                std::filesystem::create_directories(path.parent_path());
            }
            std::filesystem::path temporary;
            HANDLE file = INVALID_HANDLE_VALUE;
            const auto pid = std::to_string(GetCurrentProcessId());
            for (int attempt = 0; attempt < 16; ++attempt) {
                temporary = path;
                temporary += ".tmp-" + pid + "-" + random_hex_u64();
                file = CreateFileW(
                    temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE) {
                    break;
                }
                if (GetLastError() != ERROR_FILE_EXISTS) {
                    throw std::runtime_error(
                        "Cannot create temporary settings file (Windows error " +
                        std::to_string(GetLastError()) + ")");
                }
            }
            if (file == INVALID_HANDLE_VALUE) {
                throw std::runtime_error("Cannot allocate unique temporary settings file.");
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
            if (error == ERROR_SUCCESS &&
                !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                error = GetLastError();
            }
            if (error != ERROR_SUCCESS) {
                DeleteFileW(temporary.c_str());
                throw std::runtime_error(
                    "Cannot save settings file (Windows error " + std::to_string(error) + ")");
            }
        }

        std::string sanitize_single_line(std::string_view input)
        {
            std::string clean;
            clean.reserve(input.size());
            for (const char raw : input) {
                const auto ch = static_cast<unsigned char>(raw);
                if (ch >= 0x20 && ch != 0x7F) {
                    clean.push_back(raw);
                }
            }
            return clean;
        }
    }

    bool is_supported_hotkey_vk(std::uint32_t vk) noexcept
    {
        return (vk >= 0x70 && vk <= 0x7B) ||
               (vk >= 0x41 && vk <= 0x5A) ||
               (vk >= 0x30 && vk <= 0x39) ||
               (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) ||
               vk == VK_MULTIPLY || vk == VK_ADD || vk == VK_SUBTRACT || vk == VK_DIVIDE ||
               vk == VK_INSERT || vk == VK_HOME || vk == VK_END ||
               vk == VK_PRIOR || vk == VK_NEXT || vk == VK_PAUSE || vk == VK_OEM_3;
    }

    void apply_hotkey_preset(DirectorSettings& settings, HotkeyPreset preset) noexcept
    {
        settings.controls_schema_version = 2;
        settings.toggle_hotkey = HotkeyBinding{VK_F8, true, false, false, true};
        if (preset == HotkeyPreset::numpad) {
            settings.rec_start_hotkey = HotkeyBinding{VK_NUMPAD7, false, false, false, true};
            settings.rec_pause_hotkey = HotkeyBinding{VK_NUMPAD8, false, false, false, true};
            settings.rec_stop_hotkey = HotkeyBinding{VK_NUMPAD9, false, false, false, true};
        } else {
            settings.rec_start_hotkey = HotkeyBinding{VK_F6, true, false, false, true};
            settings.rec_pause_hotkey = HotkeyBinding{VK_F7, true, false, false, true};
            settings.rec_stop_hotkey = HotkeyBinding{VK_F10, true, false, false, true};
        }
    }

    std::string format_hotkey(const HotkeyBinding& binding)
    {
        if (!binding.enabled || !is_supported_hotkey_vk(binding.vk_code)) {
            return "Disabled";
        }
        std::string out;
        if (binding.ctrl) {
            out += "Ctrl+";
        }
        if (binding.shift) {
            out += "Shift+";
        }
        if (binding.alt) {
            out += "Alt+";
        }
        out += key_name_for_vk(binding.vk_code);
        return out;
    }

    HotkeyBinding parse_hotkey(std::string_view text)
    {
        const std::string trimmed = trim(text);
        const std::string lowered = to_lower(trimmed);
        if (lowered == "disabled" || lowered == "none" || lowered == "unbound") {
            return HotkeyBinding{0, false, false, false, false};
        }
        if (trimmed.empty()) {
            throw std::runtime_error("Hotkey string cannot be empty.");
        }

        HotkeyBinding result{};
        result.shift = false;
        result.ctrl = false;
        result.alt = false;
        result.enabled = true;
        result.vk_code = 0;

        std::size_t pos = 0;
        while (pos <= trimmed.size()) {
            const std::size_t next = trimmed.find('+', pos);
            const std::string token = trim(
                next == std::string::npos
                    ? std::string_view{trimmed}.substr(pos)
                    : std::string_view{trimmed}.substr(pos, next - pos));
            if (token.empty()) {
                throw std::runtime_error("Malformed hotkey binding token.");
            }
            const std::string token_lower = to_lower(token);
            if (token_lower == "shift") {
                result.shift = true;
            } else if (token_lower == "ctrl" || token_lower == "control") {
                result.ctrl = true;
            } else if (token_lower == "alt") {
                result.alt = true;
            } else {
                if (result.vk_code != 0) {
                    throw std::runtime_error("Hotkey can specify only one primary key.");
                }
                result.vk_code = vk_for_key_name(token);
                if (!is_supported_hotkey_vk(result.vk_code)) {
                    throw std::runtime_error("Unsupported hotkey primary key: " + token);
                }
            }
            if (next == std::string::npos) {
                break;
            }
            pos = next + 1;
        }

        if (!is_supported_hotkey_vk(result.vk_code)) {
            throw std::runtime_error("Hotkey must include a supported non-modifier key.");
        }
        return result;
    }

    bool matches_hotkey(
        const HotkeyBinding& binding,
        std::uint32_t vk,
        bool shift,
        bool ctrl,
        bool alt) noexcept
    {
        return binding.enabled &&
               binding.vk_code == vk &&
               binding.shift == shift &&
               binding.ctrl == ctrl &&
               binding.alt == alt;
    }

    DirectorSettings load_director_settings(const std::filesystem::path& ini_path)
    {
        DirectorSettings settings;
        std::ifstream file(ini_path, std::ios::binary);
        if (!file.is_open()) {
            return settings;
        }

        int file_schema_version = 1;
        bool saw_rec_start = false;
        bool saw_rec_stop = false;
        bool saw_rec_pause = false;

        std::string section;
        std::string line;
        while (std::getline(file, line)) {
            const std::string clean = trim(line);
            if (clean.empty() || clean[0] == ';' || clean[0] == '#') {
                continue;
            }
            if (clean.front() == '[' && clean.back() == ']') {
                section = to_lower(trim(std::string_view{clean}.substr(1, clean.size() - 2)));
                continue;
            }
            const std::size_t eq = clean.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string key = to_lower(trim(std::string_view{clean}.substr(0, eq)));
            const std::string value = trim(std::string_view{clean}.substr(eq + 1));

            try {
                if (section == "controls") {
                    if (key == "controlsschemaversion") {
                        file_schema_version = std::stoi(value);
                    } else if (key == "togglehotkey") {
                        settings.toggle_hotkey = parse_hotkey(value);
                    } else if (key == "recordstarthotkey") {
                        settings.rec_start_hotkey = parse_hotkey(value);
                        saw_rec_start = true;
                    } else if (key == "recordstophotkey") {
                        settings.rec_stop_hotkey = parse_hotkey(value);
                        saw_rec_stop = true;
                    } else if (key == "recordpausehotkey") {
                        settings.rec_pause_hotkey = parse_hotkey(value);
                        saw_rec_pause = true;
                    }
                } else if (section == "ui" && key == "panelopacity") {
                    const float parsed = std::stof(value);
                    if (std::isfinite(parsed)) {
                        settings.panel_opacity = std::clamp(parsed, 0.40F, 1.00F);
                    }
                } else if (section == "debug" && key == "tracelogging") {
                    const std::string lower_val = to_lower(value);
                    settings.trace_logging = (lower_val == "1" || lower_val == "true" || lower_val == "yes");
                } else if (section == "storage") {
                    if (key == "maxstoragegb") {
                        const double parsed = std::stod(value);
                        if (std::isfinite(parsed)) {
                            settings.storage_config.max_storage_gb = std::clamp(parsed, 0.25, 2000.0);
                        }
                    } else if (key == "minfreediskgb") {
                        const double parsed = std::stod(value);
                        if (std::isfinite(parsed)) {
                            settings.storage_config.min_free_disk_gb = std::clamp(parsed, 0.10, 500.0);
                        }
                    } else if (key == "takesfolder") {
                        settings.storage_config.takes_folder = sanitize_single_line(value);
                    } else if (key == "screenshotsfolder") {
                        settings.storage_config.screenshots_folder = sanitize_single_line(value);
                    }
                } else if (section == "export") {
                    const std::string lower_val = to_lower(value);
                    if (key == "format") {
                        settings.export_config.format =
                            (lower_val == "png_sequence") ? ExportFormat::png_sequence : ExportFormat::mp4_h264_mf;
                    } else if (key == "preset") {
                        if (lower_val == "fast_preview") {
                            settings.export_config.preset = QualityPreset::fast_preview;
                        } else if (lower_val == "high_quality") {
                            settings.export_config.preset = QualityPreset::high_quality;
                        } else {
                            settings.export_config.preset = QualityPreset::balanced;
                        }
                    } else if (key == "width") {
                        settings.export_config.width = std::clamp(std::stoi(value), 640, 7680);
                    } else if (key == "height") {
                        settings.export_config.height = std::clamp(std::stoi(value), 360, 4320);
                    } else if (key == "fps") {
                        const int parsed_fps = std::stoi(value);
                        if (parsed_fps == 24 || parsed_fps == 30 || parsed_fps == 60) {
                            settings.export_config.fps = parsed_fps;
                        }
                    } else if (key == "includegameaudio") {
                        settings.export_config.include_game_audio = (lower_val == "1" || lower_val == "true");
                    } else if (key == "outputfolder") {
                        settings.export_config.output_folder = sanitize_single_line(value);
                    } else if (key == "masterfadeinsec") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.master_fade_in_sec = std::clamp(parsed, 0.0F, 3.0F);
                        }
                    } else if (key == "masterfadeoutsec") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.master_fade_out_sec = std::clamp(parsed, 0.0F, 3.0F);
                        }
                    } else if (key == "titletext") {
                        settings.export_config.title_text = sanitize_single_line(value);
                    } else if (key == "titlesubtitle") {
                        settings.export_config.title_subtitle = sanitize_single_line(value);
                    } else if (key == "titlestartsec") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_start_sec = std::clamp(parsed, 0.0F, 120.0F);
                        }
                    } else if (key == "titledurationsec") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_duration_sec = std::clamp(parsed, 0.5F, 15.0F);
                        }
                    } else if (key == "titlefadesec") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_fade_sec = std::clamp(parsed, 0.0F, 3.0F);
                        }
                    } else if (key == "titleposition") {
                        settings.export_config.title_position = std::clamp(std::stoi(value), 0, 8);
                    } else if (key == "titleoffsetxpct") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_offset_x_pct = std::clamp(parsed, -45.0F, 45.0F);
                        }
                    } else if (key == "titleoffsetypct") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_offset_y_pct = std::clamp(parsed, -45.0F, 45.0F);
                        }
                    } else if (key == "titlescale") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_scale = std::clamp(parsed, 0.6F, 2.0F);
                        }
                    } else if (key == "titleboxopacity") {
                        const float parsed = std::stof(value);
                        if (std::isfinite(parsed)) {
                            settings.export_config.title_box_opacity = std::clamp(parsed, 0.0F, 1.0F);
                        }
                    } else if (key == "titleaccenttheme") {
                        settings.export_config.title_accent_theme = std::clamp(std::stoi(value), 0, 3);
                    } else if (key == "titlesafemargin") {
                        settings.export_config.title_safe_margin =
                            (lower_val == "1" || lower_val == "true" || lower_val == "yes");
                    }
                }
            } catch (const std::exception&) {
                // Ignore individual malformed settings lines and keep safe defaults.
            }
        }
        if (file_schema_version < 2) {
            const auto is_legacy = [](const HotkeyBinding& hk, std::uint32_t expected_vk) {
                return hk.enabled && hk.vk_code == expected_vk && hk.shift && !hk.ctrl && !hk.alt;
            };
            const bool legacy_triple =
                (!saw_rec_start || is_legacy(settings.rec_start_hotkey, 0x52)) &&
                (!saw_rec_stop || is_legacy(settings.rec_stop_hotkey, 0x53)) &&
                (!saw_rec_pause || is_legacy(settings.rec_pause_hotkey, 0x50));
            if (legacy_triple) {
                settings.rec_start_hotkey = HotkeyBinding{VK_F6, true, false, false, true};
                settings.rec_pause_hotkey = HotkeyBinding{VK_F7, true, false, false, true};
                settings.rec_stop_hotkey = HotkeyBinding{VK_F10, true, false, false, true};
            }
        }
        settings.controls_schema_version = 2;
        return settings;
    }

    void save_director_settings(const DirectorSettings& settings, const std::filesystem::path& ini_path)
    {
        const float opacity = std::clamp(settings.panel_opacity, 0.40F, 1.00F);
        const int width = std::clamp(settings.export_config.width, 640, 7680);
        const int height = std::clamp(settings.export_config.height, 360, 4320);
        const int fps = (settings.export_config.fps == 24 || settings.export_config.fps == 60)
                            ? settings.export_config.fps
                            : 30;

        const char* format_str =
            settings.export_config.format == ExportFormat::png_sequence ? "png_sequence" : "mp4_h264_mf";
        const char* preset_str = "balanced";
        if (settings.export_config.preset == QualityPreset::fast_preview) {
            preset_str = "fast_preview";
        } else if (settings.export_config.preset == QualityPreset::high_quality) {
            preset_str = "high_quality";
        }

        const double max_storage_gb = std::clamp(settings.storage_config.max_storage_gb, 0.25, 2000.0);
        const double min_free_disk_gb = std::clamp(settings.storage_config.min_free_disk_gb, 0.10, 500.0);

        std::ostringstream out;
        out << "; Skyrim Cinema configuration (UTF-8)\r\n"
            << "[Controls]\r\n"
            << "ControlsSchemaVersion=" << settings.controls_schema_version << "\r\n"
            << "ToggleHotkey=" << format_hotkey(settings.toggle_hotkey) << "\r\n"
            << "RecordStartHotkey=" << format_hotkey(settings.rec_start_hotkey) << "\r\n"
            << "RecordStopHotkey=" << format_hotkey(settings.rec_stop_hotkey) << "\r\n"
            << "RecordPauseHotkey=" << format_hotkey(settings.rec_pause_hotkey) << "\r\n\r\n"
            << "[UI]\r\n"
            << "PanelOpacity=" << opacity << "\r\n\r\n"
            << "[Debug]\r\n"
            << "TraceLogging=" << (settings.trace_logging ? 1 : 0) << "\r\n\r\n"
            << "[Storage]\r\n"
            << "MaxStorageGB=" << max_storage_gb << "\r\n"
            << "MinFreeDiskGB=" << min_free_disk_gb << "\r\n"
            << "TakesFolder=" << sanitize_single_line(settings.storage_config.takes_folder) << "\r\n"
            << "ScreenshotsFolder=" << sanitize_single_line(settings.storage_config.screenshots_folder) << "\r\n\r\n"
            << "[Export]\r\n"
            << "Format=" << format_str << "\r\n"
            << "Preset=" << preset_str << "\r\n"
            << "Width=" << width << "\r\n"
            << "Height=" << height << "\r\n"
            << "FPS=" << fps << "\r\n"
            << "IncludeGameAudio=" << (settings.export_config.include_game_audio ? 1 : 0) << "\r\n"
            << "OutputFolder=" << sanitize_single_line(settings.export_config.output_folder) << "\r\n"
            << "MasterFadeInSec=" << std::clamp(settings.export_config.master_fade_in_sec, 0.0F, 3.0F) << "\r\n"
            << "MasterFadeOutSec=" << std::clamp(settings.export_config.master_fade_out_sec, 0.0F, 3.0F) << "\r\n"
            << "TitleText=" << sanitize_single_line(settings.export_config.title_text) << "\r\n"
            << "TitleSubtitle=" << sanitize_single_line(settings.export_config.title_subtitle) << "\r\n"
            << "TitleStartSec=" << std::clamp(settings.export_config.title_start_sec, 0.0F, 120.0F) << "\r\n"
            << "TitleDurationSec=" << std::clamp(settings.export_config.title_duration_sec, 0.5F, 15.0F) << "\r\n"
            << "TitleFadeSec=" << std::clamp(settings.export_config.title_fade_sec, 0.0F, 3.0F) << "\r\n"
            << "TitlePosition=" << std::clamp(settings.export_config.title_position, 0, 8) << "\r\n"
            << "TitleOffsetXPct=" << std::clamp(settings.export_config.title_offset_x_pct, -45.0F, 45.0F) << "\r\n"
            << "TitleOffsetYPct=" << std::clamp(settings.export_config.title_offset_y_pct, -45.0F, 45.0F) << "\r\n"
            << "TitleScale=" << std::clamp(settings.export_config.title_scale, 0.6F, 2.0F) << "\r\n"
            << "TitleBoxOpacity=" << std::clamp(settings.export_config.title_box_opacity, 0.0F, 1.0F) << "\r\n"
            << "TitleAccentTheme=" << std::clamp(settings.export_config.title_accent_theme, 0, 3) << "\r\n"
            << "TitleSafeMargin=" << (settings.export_config.title_safe_margin ? 1 : 0) << "\r\n";
        atomic_write_text(ini_path, out.str());
    }

    std::u16string translate_vk_to_text_utf16(
        std::uint32_t vk,
        bool shift,
        bool caps_lock) noexcept
    {
        if (vk == 0U || vk >= 256U || vk == VK_ESCAPE || vk == VK_RETURN || vk == VK_TAB || vk == VK_BACK) {
            return {};
        }

        BYTE kbd_state[256]{};
        if (shift) {
            kbd_state[VK_SHIFT] = 0x80U;
            kbd_state[VK_LSHIFT] = 0x80U;
        }
        if (caps_lock) {
            kbd_state[VK_CAPITAL] = 0x01U;
        }

        const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        wchar_t buf[8]{};
        const int rc = ToUnicode(vk, scan, kbd_state, buf, 8, 0x4U);
        std::u16string out;
        if (rc > 0) {
            for (int i = 0; i < rc && i < 8; ++i) {
                const auto ch = static_cast<unsigned int>(buf[i]);
                if (ch >= 0x20U && ch != 0x7FU) {
                    out.push_back(static_cast<char16_t>(ch));
                }
            }
        }
        return out;
    }
}
