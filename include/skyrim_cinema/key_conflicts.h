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
} // namespace skyrim_cinema
