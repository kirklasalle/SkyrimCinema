#include "skyrim_cinema/key_conflicts.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace skyrim_cinema
{
    namespace
    {
        void add_finding(
            ConflictReport& report,
            ConflictSeverity severity,
            std::string source,
            std::string detail)
        {
            if (static_cast<std::uint8_t>(severity) > static_cast<std::uint8_t>(report.worst)) {
                report.worst = severity;
            }
            report.findings.push_back(ConflictFinding{severity, std::move(source), std::move(detail)});
        }

        const HotkeyBinding& slot_binding(const DirectorSettings& s, HotkeySlot slot) noexcept
        {
            switch (slot) {
            case HotkeySlot::toggle:
                return s.toggle_hotkey;
            case HotkeySlot::rec_start:
                return s.rec_start_hotkey;
            case HotkeySlot::rec_pause:
                return s.rec_pause_hotkey;
            case HotkeySlot::rec_stop:
            default:
                return s.rec_stop_hotkey;
            }
        }

        [[nodiscard]] bool same_chord(const HotkeyBinding& a, const HotkeyBinding& b) noexcept
        {
            return a.enabled && b.enabled &&
                   a.vk_code == b.vk_code &&
                   a.shift == b.shift &&
                   a.ctrl == b.ctrl &&
                   a.alt == b.alt;
        }
    } // namespace

    std::vector<GameKeyBinding> default_skyrim_control_map()
    {
        return {
            {'W', "Gameplay", "Forward"},
            {'S', "Gameplay", "Back"},
            {'A', "Gameplay", "Strafe Left"},
            {'D', "Gameplay", "Strafe Right"},
            {'E', "Gameplay", "Activate"},
            {'R', "Gameplay", "Ready Weapon"},
            {'F', "Gameplay", "Toggle POV"},
            {'Q', "Gameplay", "Favorites"},
            {VK_TAB, "Gameplay", "Tween Menu"},
            {VK_SPACE, "Gameplay", "Jump"},
            {'P', "Gameplay", "Magic Menu"},
            {'I', "Gameplay", "Inventory"},
            {'M', "Gameplay", "Map"},
            {'J', "Gameplay", "Journal"},
            {'C', "Gameplay", "Auto-Move"},
            {'Z', "Gameplay", "Shout"},
            {VK_SHIFT, "Gameplay", "Run"},
            {VK_CONTROL, "Gameplay", "Sneak"},
            {VK_MENU, "Gameplay", "Sprint"},
            {VK_F5, "Gameplay", "Quicksave"},
            {VK_F9, "Gameplay", "Quickload"},
            {VK_OEM_3, "Gameplay", "Console"},
            {VK_ESCAPE, "Gameplay", "Pause"},
        };
    }

    std::uint32_t dinput_scancode_to_vk(std::uint32_t dik) noexcept
    {
        switch (dik) {
        case 0x01: return VK_ESCAPE;
        case 0x02: return '1';
        case 0x03: return '2';
        case 0x04: return '3';
        case 0x05: return '4';
        case 0x06: return '5';
        case 0x07: return '6';
        case 0x08: return '7';
        case 0x09: return '8';
        case 0x0A: return '9';
        case 0x0B: return '0';
        case 0x0E: return VK_BACK;
        case 0x0F: return VK_TAB;
        case 0x10: return 'Q';
        case 0x11: return 'W';
        case 0x12: return 'E';
        case 0x13: return 'R';
        case 0x14: return 'T';
        case 0x15: return 'Y';
        case 0x16: return 'U';
        case 0x17: return 'I';
        case 0x18: return 'O';
        case 0x19: return 'P';
        case 0x1C: return VK_RETURN;
        case 0x1D: return VK_CONTROL;
        case 0x1E: return 'A';
        case 0x1F: return 'S';
        case 0x20: return 'D';
        case 0x21: return 'F';
        case 0x22: return 'G';
        case 0x23: return 'H';
        case 0x24: return 'J';
        case 0x25: return 'K';
        case 0x26: return 'L';
        case 0x29: return VK_OEM_3;
        case 0x2A: return VK_SHIFT;
        case 0x2C: return 'Z';
        case 0x2D: return 'X';
        case 0x2E: return 'C';
        case 0x2F: return 'V';
        case 0x30: return 'B';
        case 0x31: return 'N';
        case 0x32: return 'M';
        case 0x36: return VK_SHIFT;
        case 0x37: return VK_MULTIPLY;
        case 0x38: return VK_MENU;
        case 0x39: return VK_SPACE;
        case 0x3A: return VK_CAPITAL;
        case 0x3B: return VK_F1;
        case 0x3C: return VK_F2;
        case 0x3D: return VK_F3;
        case 0x3E: return VK_F4;
        case 0x3F: return VK_F5;
        case 0x40: return VK_F6;
        case 0x41: return VK_F7;
        case 0x42: return VK_F8;
        case 0x43: return VK_F9;
        case 0x44: return VK_F10;
        case 0x47: return VK_NUMPAD7;
        case 0x48: return VK_NUMPAD8;
        case 0x49: return VK_NUMPAD9;
        case 0x4A: return VK_SUBTRACT;
        case 0x4B: return VK_NUMPAD4;
        case 0x4C: return VK_NUMPAD5;
        case 0x4D: return VK_NUMPAD6;
        case 0x4E: return VK_ADD;
        case 0x4F: return VK_NUMPAD1;
        case 0x50: return VK_NUMPAD2;
        case 0x51: return VK_NUMPAD3;
        case 0x52: return VK_NUMPAD0;
        case 0x57: return VK_F11;
        case 0x58: return VK_F12;
        case 0x9D: return VK_CONTROL;
        case 0xB5: return VK_DIVIDE;
        case 0xB8: return VK_MENU;
        case 0xC5: return VK_PAUSE;
        case 0xC7: return VK_HOME;
        case 0xC9: return VK_PRIOR;
        case 0xCF: return VK_END;
        case 0xD1: return VK_NEXT;
        case 0xD2: return VK_INSERT;
        case 0xD3: return VK_DELETE;
        default: return 0;
        }
    }

    ConflictReport analyze_hotkey_conflict(
        HotkeySlot slot,
        const HotkeyBinding& candidate,
        const DirectorSettings& settings,
        const std::vector<GameKeyBinding>& game_bindings)
    {
        ConflictReport report;
        if (!candidate.enabled) {
            add_finding(report, ConflictSeverity::clean, "Disabled", "Hotkey is currently unbound.");
            return report;
        }

        const bool bare = !candidate.shift && !candidate.ctrl && !candidate.alt;

        // Layer 0: OS / Kernel reserved keys.
        if (candidate.vk_code == VK_ESCAPE || candidate.vk_code == VK_SNAPSHOT ||
            candidate.vk_code == VK_LWIN || candidate.vk_code == VK_RWIN ||
            (candidate.alt && (candidate.vk_code == VK_F4 || candidate.vk_code == VK_TAB))) {
            add_finding(
                report,
                ConflictSeverity::forbidden,
                "OS / Window Manager",
                "Reserved system key or window-switching chord cannot be safely bound.");
        }

        // Layer 4: Internal Scope A duplicate check.
        constexpr std::array<HotkeySlot, 4> kAllSlots = {
            HotkeySlot::toggle, HotkeySlot::rec_start, HotkeySlot::rec_pause, HotkeySlot::rec_stop};
        for (const auto other_slot : kAllSlots) {
            if (other_slot == slot) {
                continue;
            }
            if (same_chord(candidate, slot_binding(settings, other_slot))) {
                report.has_internal_duplicate = true;
                report.duplicate_slot = other_slot;
                add_finding(
                    report,
                    ConflictSeverity::forbidden,
                    "Skyrim Cinema",
                    std::string{"Duplicate chord already assigned to '"} +
                        hotkey_slot_label(other_slot) + "'.");
                break;
            }
        }

        // Layer 1: GPU / Launcher / Post-Process overlays.
        if ((candidate.shift && !candidate.ctrl && !candidate.alt && candidate.vk_code == VK_TAB) ||
            (bare && candidate.vk_code == VK_F12)) {
            add_finding(
                report,
                ConflictSeverity::high,
                "Steam Overlay",
                "Collides with Steam Overlay / Screenshot shortcut.");
        }
        if (candidate.alt && !candidate.ctrl && !candidate.shift &&
            (candidate.vk_code == 'Z' || (candidate.vk_code >= VK_F1 && candidate.vk_code <= VK_F10))) {
            add_finding(
                report,
                ConflictSeverity::high,
                "NVIDIA Overlay",
                "Collides with GeForce / NVIDIA App default overlay or ShadowPlay shortcut.");
        }
        if ((candidate.ctrl && candidate.shift && !candidate.alt &&
             (candidate.vk_code == 'R' || candidate.vk_code == 'S')) ||
            (candidate.alt && !candidate.ctrl && !candidate.shift && candidate.vk_code == 'R')) {
            add_finding(
                report,
                ConflictSeverity::high,
                "AMD Adrenalin",
                "Collides with AMD Radeon overlay/instant-replay shortcut.");
        }
        if (candidate.shift && !candidate.ctrl && !candidate.alt &&
            (candidate.vk_code == VK_RETURN || candidate.vk_code == VK_F12)) {
            add_finding(
                report,
                ConflictSeverity::high,
                "ENB Series",
                "Collides with ENB GUI / FPS limit toggle.");
        }
        if (bare && candidate.vk_code == VK_HOME) {
            add_finding(report, ConflictSeverity::high, "ReShade", "Collides with default ReShade menu toggle.");
        }
        if (candidate.shift && !candidate.ctrl && !candidate.alt && candidate.vk_code == VK_OEM_3) {
            add_finding(report, ConflictSeverity::high, "Discord Overlay", "Collides with Discord in-game overlay.");
        }
        if (bare && candidate.vk_code == VK_END) {
            add_finding(
                report, ConflictSeverity::medium, "Community Shaders", "Often opens Community Shaders UI.");
        }

        // Layer 2: Skyrim SE ControlMap (including live ControlMap_Custom.txt overrides).
        bool shift_used_in_gameplay = false;
        bool ctrl_used_in_gameplay = false;
        bool alt_used_in_gameplay = false;
        for (const auto& gb : game_bindings) {
            if (gb.vk_code == VK_SHIFT && gb.context == "Gameplay") {
                shift_used_in_gameplay = true;
            } else if (gb.vk_code == VK_CONTROL && gb.context == "Gameplay") {
                ctrl_used_in_gameplay = true;
            } else if (gb.vk_code == VK_MENU && gb.context == "Gameplay") {
                alt_used_in_gameplay = true;
            }
        }

        for (const auto& gb : game_bindings) {
            if (gb.vk_code != candidate.vk_code) {
                continue;
            }
            if (bare && gb.context == "Gameplay") {
                const bool critical_key =
                    gb.vk_code == 'W' || gb.vk_code == 'A' || gb.vk_code == 'S' || gb.vk_code == 'D' ||
                    gb.vk_code == 'E' || gb.vk_code == VK_TAB || gb.vk_code == VK_OEM_3;
                add_finding(
                    report,
                    critical_key ? ConflictSeverity::forbidden : ConflictSeverity::high,
                    "Skyrim ControlMap",
                    "Bare key triggers gameplay event '" + gb.event_name + "'.");
            } else if (candidate.shift && !candidate.ctrl && !candidate.alt &&
                       shift_used_in_gameplay && gb.context == "Gameplay") {
                add_finding(
                    report,
                    ConflictSeverity::high,
                    "Skyrim ControlMap",
                    "Shift+Key collides while walking ('Shift' = Run/Walk + key = '" + gb.event_name + "').");
            }
        }

        if (candidate.ctrl && ctrl_used_in_gameplay) {
            add_finding(
                report,
                ConflictSeverity::medium,
                "Skyrim ControlMap",
                "Ctrl modifier taps Skyrim 'Sneak' unless Sneak is rebound.");
        }
        if (candidate.alt && alt_used_in_gameplay) {
            add_finding(
                report,
                ConflictSeverity::medium,
                "Skyrim ControlMap",
                "Alt modifier triggers Skyrim 'Sprint' while pressed in gameplay.");
        }

        // Layer 3: Common SKSE / MCM bare function keys.
        if (bare && candidate.vk_code >= VK_F1 && candidate.vk_code <= VK_F4) {
            add_finding(
                report,
                ConflictSeverity::medium,
                "SKSE / Mod Convention",
                "Bare F1-F4 keys are commonly claimed by gameplay/camera mods.");
        }

        if (report.findings.empty()) {
            add_finding(report, ConflictSeverity::clean, "Verified", "No OS, overlay, or Skyrim ControlMap conflicts.");
        }
        return report;
    }

    HotkeyBinding suggest_clean_hotkey(
        HotkeySlot slot,
        const DirectorSettings& settings,
        const std::vector<GameKeyBinding>& game_bindings)
    {
        static constexpr std::array<HotkeyBinding, 16> kCandidates = {{
            {VK_F8, true, false, false, true},
            {VK_F6, true, false, false, true},
            {VK_F7, true, false, false, true},
            {VK_F10, true, false, false, true},
            {VK_F11, true, false, false, true},
            {VK_NUMPAD7, false, false, false, true},
            {VK_NUMPAD8, false, false, false, true},
            {VK_NUMPAD9, false, false, false, true},
            {VK_NUMPAD4, false, false, false, true},
            {VK_NUMPAD5, false, false, false, true},
            {VK_NUMPAD6, false, false, false, true},
            {VK_INSERT, true, false, false, true},
            {VK_PRIOR, true, false, false, true},
            {VK_NEXT, true, false, false, true},
            {VK_F6, true, true, false, true},
            {VK_F7, true, true, false, true},
        }};

        for (const auto& candidate : kCandidates) {
            const auto report = analyze_hotkey_conflict(slot, candidate, settings, game_bindings);
            if (report.worst == ConflictSeverity::clean) {
                return candidate;
            }
        }
        return {VK_NUMPAD0, false, false, false, true};
    }

    const char* conflict_severity_label(ConflictSeverity severity) noexcept
    {
        switch (severity) {
        case ConflictSeverity::clean:
            return "CLEAN";
        case ConflictSeverity::medium:
            return "WARN";
        case ConflictSeverity::high:
            return "CONFLICT";
        case ConflictSeverity::forbidden:
            return "BLOCKED";
        }
        return "UNKNOWN";
    }

    const char* hotkey_slot_label(HotkeySlot slot) noexcept
    {
        switch (slot) {
        case HotkeySlot::toggle:
            return "Toggle Panel";
        case HotkeySlot::rec_start:
            return "Start Recording";
        case HotkeySlot::rec_pause:
            return "Pause/Resume Rec";
        case HotkeySlot::rec_stop:
            return "Stop Recording";
        }
        return "Hotkey";
    }

    std::vector<PanelShortcutInfo> panel_nle_shortcuts()
    {
        return {
            {"J / K / L", "Shuttle Reverse / Pause / Forward (-8x..+8x)", "Transport"},
            {"K+J / K+L", "Precision Slow Jog (-0.25x / +0.25x)", "Transport"},
            {"Space", "Toggle Play / Pause", "Transport"},
            {"Left / Right", "Step -1 / +1 Frame", "Transport"},
            {"Home / End", "Jump Playhead to Start / End", "Transport"},
            {"I / O", "Mark In / Mark Out in Source Monitor", "Editing"},
            {"A", "Cut & Continue to Timeline (advances In)", "Editing"},
            {"C", "Razor / Split Selected Clip at Playhead", "Editing"},
            {"Delete", "Remove Selected Clip from Timeline", "Editing"},
            {"[ / ] | Ctrl+=/-", "Zoom Timeline Out / In (or Ctrl+Wheel)", "Timeline"},
            {"1 - 4", "Switch Active Camera Rig (1-4)", "Camera"},
            {"Ctrl+Z / Ctrl+Y", "Undo / Redo Timeline Edit", "Editing"},
            {"Ctrl+D", "Duplicate Selected Clip", "Editing"},
            {"Ctrl+S", "Save Settings to SkyrimCinema.ini", "System"},
            {"Esc", "Close Director Panel (returns input to Skyrim)", "Panel"},
        };
    }

    ControlSuspensionAction plan_control_suspend(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        bool cur_ignore_kbm,
        std::uint32_t suspend_mask,
        bool in_freecam) noexcept
    {
        (void)cur_ignore_kbm;
        ControlSuspensionAction action{};
        st.ever_touched = true;
        st.post_release_verify_ticks = 0;
        st.last_release_restore_mask = 0U;

        if (!st.have_saved_ignore_km) {
            // Skyrim gameplay must never permanently restore ignoreKeyboardMouse = true.
            st.saved_ignore_km = false;
            st.have_saved_ignore_km = true;
        }
        if (!st.have_saved_controls) {
            st.saved_enabled_controls =
                (in_freecam || (cur_enabled_bits & suspend_mask) == 0U)
                    ? (cur_enabled_bits | suspend_mask)
                    : cur_enabled_bits;
            st.cinema_cleared_controls = 0U;
            st.have_saved_controls = true;
        }

        action.set_ignore_kbm = true;
        action.ignore_kbm_value = true;

        const std::uint32_t to_disable = cur_enabled_bits & suspend_mask;
        if (to_disable != 0U) {
            st.cinema_cleared_controls |= to_disable;
            action.bits_to_disable = to_disable;
        }
        return action;
    }

    ControlSuspensionAction plan_control_release(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        std::uint32_t suspend_mask) noexcept
    {
        ControlSuspensionAction action{};
        if (st.have_saved_controls) {
            const std::uint32_t restore_target =
                (st.saved_enabled_controls | st.cinema_cleared_controls) & suspend_mask;
            action.bits_to_enable = restore_target & ~cur_enabled_bits;
            st.last_release_restore_mask = restore_target;
            st.post_release_verify_ticks = 6;
            st.cinema_cleared_controls = 0U;
            st.have_saved_controls = false;
        }
        if (st.have_saved_ignore_km) {
            action.set_ignore_kbm = true;
            action.ignore_kbm_value = false;
            st.saved_ignore_km = false;
            st.have_saved_ignore_km = false;
        }
        return action;
    }

    ControlSuspensionAction plan_control_watchdog_heal(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        bool cur_ignore_kbm,
        bool gameplay_unpaused_and_no_menus,
        bool engine_freecam_active) noexcept
    {
        ControlSuspensionAction action{};
        if (!st.ever_touched || st.have_saved_controls || st.have_saved_ignore_km ||
            !gameplay_unpaused_and_no_menus || engine_freecam_active) {
            return action;
        }
        if (cur_ignore_kbm) {
            action.set_ignore_kbm = true;
            action.ignore_kbm_value = false;
            action.watchdog_healed = true;
        }
        if (st.post_release_verify_ticks > 0) {
            --st.post_release_verify_ticks;
            const std::uint32_t missing = st.last_release_restore_mask & ~cur_enabled_bits;
            if (missing != 0U) {
                action.bits_to_enable = missing;
                action.watchdog_healed = true;
            }
        }
        return action;
    }

    ControlSuspensionAction plan_control_force_reset(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        std::uint32_t suspend_mask) noexcept
    {
        st.have_saved_ignore_km = false;
        st.saved_ignore_km = false;
        st.have_saved_controls = false;
        st.saved_enabled_controls = 0U;
        st.cinema_cleared_controls = 0U;
        st.ever_touched = true;
        st.last_release_restore_mask = suspend_mask;
        st.post_release_verify_ticks = 6;

        ControlSuspensionAction action{};
        action.set_ignore_kbm = true;
        action.ignore_kbm_value = false;
        action.bits_to_enable = suspend_mask & ~cur_enabled_bits;
        return action;
    }
} // namespace skyrim_cinema
