#pragma once

#include "skyrim_cinema/hotkey_config.h"

#include <cstdint>
#include <string>
#include <vector>

namespace skyrim_cinema
{
    enum class ConflictSeverity : std::uint8_t
    {
        clean = 0,
        medium = 1,
        high = 2,
        forbidden = 3,
    };

    enum class HotkeySlot : std::uint8_t
    {
        toggle = 0,
        rec_start = 1,
        rec_pause = 2,
        rec_stop = 3,
    };

    struct GameKeyBinding
    {
        std::uint32_t vk_code{0};
        std::string context;
        std::string event_name;
    };

    struct ConflictFinding
    {
        ConflictSeverity severity{ConflictSeverity::clean};
        std::string source;
        std::string detail;
    };

    struct ConflictReport
    {
        ConflictSeverity worst{ConflictSeverity::clean};
        std::vector<ConflictFinding> findings{};
        bool has_internal_duplicate{false};
        HotkeySlot duplicate_slot{HotkeySlot::toggle};
    };

    struct PanelShortcutInfo
    {
        const char* keys;
        const char* action;
        const char* category;
    };

    /// Standard Skyrim SE keyboard mapping baseline used in offline tests or when ControlMap is unavailable.
    [[nodiscard]] std::vector<GameKeyBinding> default_skyrim_control_map();

    /// Translates a DirectInput scancode (DIK_*) stored in RE::ControlMap into a Win32 VK_* code.
    [[nodiscard]] std::uint32_t dinput_scancode_to_vk(std::uint32_t dik) noexcept;

    /// Evaluates a candidate Scope A global hotkey against OS reserved keys, overlays,
    /// Skyrim's live ControlMap, common SKSE/MCM slots, and other Skyrim Cinema hotkeys.
    [[nodiscard]] ConflictReport analyze_hotkey_conflict(
        HotkeySlot slot,
        const HotkeyBinding& candidate,
        const DirectorSettings& settings,
        const std::vector<GameKeyBinding>& game_bindings);

    /// Picks the highest-priority ConflictSeverity::clean binding not conflicting with
    /// existing Scope A hotkeys, overlays, or Skyrim's ControlMap.
    [[nodiscard]] HotkeyBinding suggest_clean_hotkey(
        HotkeySlot slot,
        const DirectorSettings& settings,
        const std::vector<GameKeyBinding>& game_bindings);

    [[nodiscard]] const char* conflict_severity_label(ConflictSeverity severity) noexcept;
    [[nodiscard]] const char* hotkey_slot_label(HotkeySlot slot) noexcept;
    [[nodiscard]] std::vector<PanelShortcutInfo> panel_nle_shortcuts();

    /// Pure state machine for suspending and safely restoring Skyrim RE::ControlMap
    /// flags across overlay/Blocking Mode transitions and emergency resets.
    struct ControlSuspensionTracker
    {
        bool have_saved_ignore_km{false};
        bool saved_ignore_km{false};
        bool have_saved_controls{false};
        std::uint32_t saved_enabled_controls{0U};
        std::uint32_t cinema_cleared_controls{0U};
        std::uint32_t last_release_restore_mask{0U};
        int post_release_verify_ticks{0};
        bool ever_touched{false};
    };

    struct ControlSuspensionAction
    {
        bool set_ignore_kbm{false};
        bool ignore_kbm_value{false};
        std::uint32_t bits_to_disable{0U};
        std::uint32_t bits_to_enable{0U};
        bool watchdog_healed{false};
    };

    [[nodiscard]] ControlSuspensionAction plan_control_suspend(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        bool cur_ignore_kbm,
        std::uint32_t suspend_mask,
        bool in_freecam) noexcept;

    [[nodiscard]] ControlSuspensionAction plan_control_release(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        std::uint32_t suspend_mask) noexcept;

    [[nodiscard]] ControlSuspensionAction plan_control_watchdog_heal(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        bool cur_ignore_kbm,
        bool gameplay_unpaused_and_no_menus,
        bool engine_freecam_active) noexcept;

    [[nodiscard]] ControlSuspensionAction plan_control_force_reset(
        ControlSuspensionTracker& st,
        std::uint32_t cur_enabled_bits,
        std::uint32_t suspend_mask) noexcept;
} // namespace skyrim_cinema
