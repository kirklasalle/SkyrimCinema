#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace skyrim_cinema
{
    struct HotkeyBinding
    {
        std::uint32_t vk_code{0x77}; // VK_F8
        bool shift{true};
        bool ctrl{false};
        bool alt{false};
        bool enabled{true};
    };

    enum class ExportFormat
    {
        mp4_h264_mf,
        png_sequence
    };

    enum class QualityPreset
    {
        fast_preview,
        balanced,
        high_quality
    };

    struct ExportConfig
    {
        ExportFormat format{ExportFormat::mp4_h264_mf};
        QualityPreset preset{QualityPreset::balanced};
        int width{1920};
        int height{1080};
        int fps{30};
        bool include_game_audio{true};
        std::string output_folder;
        float master_fade_in_sec{0.0F};
        float master_fade_out_sec{0.0F};
        std::string title_text;
        std::string title_subtitle;
        float title_start_sec{0.0F};
        float title_duration_sec{3.5F};
        float title_fade_sec{0.35F};
        int title_position{0}; // 0=BL, 1=BC, 2=TC, 3=BR, 4=TL, 5=TR, 6=ML, 7=C, 8=MR
        float title_offset_x_pct{0.0F}; // [-45, +45]
        float title_offset_y_pct{0.0F}; // [-45, +45]
        float title_scale{1.0F};        // [0.6, 2.0]
        float title_box_opacity{0.72F}; // [0.0, 1.0]
        int title_accent_theme{0};      // 0=Nordic Gold, 1=Slate Blue, 2=Crimson Rec, 3=Minimal
        bool title_safe_margin{true};
    };

    struct StorageConfig
    {
        double max_storage_gb{10.0};
        double min_free_disk_gb{2.0};
        std::string takes_folder;
        std::string screenshots_folder;
    };

    enum class HotkeyPreset
    {
        function_keys = 0,
        numpad = 1,
    };

    struct DirectorSettings
    {
        int controls_schema_version{2};
        HotkeyBinding toggle_hotkey{};
        HotkeyBinding rec_start_hotkey{0x75, true, false, false, true}; // Shift+F6
        HotkeyBinding rec_stop_hotkey{0x79, true, false, false, true};  // Shift+F10
        HotkeyBinding rec_pause_hotkey{0x76, true, false, false, true}; // Shift+F7
        float panel_opacity{0.88F};
        bool trace_logging{true};
        ExportConfig export_config{};
        StorageConfig storage_config{};
    };

    [[nodiscard]] bool is_supported_hotkey_vk(std::uint32_t vk) noexcept;
    [[nodiscard]] std::string format_hotkey(const HotkeyBinding& binding);
    [[nodiscard]] HotkeyBinding parse_hotkey(std::string_view text);
    [[nodiscard]] bool matches_hotkey(
        const HotkeyBinding& binding,
        std::uint32_t vk,
        bool shift,
        bool ctrl,
        bool alt) noexcept;
    void apply_hotkey_preset(DirectorSettings& settings, HotkeyPreset preset) noexcept;

    /// Translates a Win32 virtual key + Shift/CapsLock state into UTF-16 printable text
    /// for overlays hooked over raw DirectInput windows that never dispatch `WM_CHAR`.
    [[nodiscard]] std::u16string translate_vk_to_text_utf16(
        std::uint32_t vk,
        bool shift,
        bool caps_lock) noexcept;

    [[nodiscard]] DirectorSettings load_director_settings(const std::filesystem::path& ini_path);
    void save_director_settings(const DirectorSettings& settings, const std::filesystem::path& ini_path);
}
