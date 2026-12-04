#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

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
        std::string output_filename;
        bool auto_sync_from_project{true};
        float master_audio_gain{1.0F};
        bool audio_normalize_peak{false};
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

    struct ProjectConfig
    {
        std::string project_name{"Untitled Skyrim Film"};
        std::string director_name{"Kirk LaSalle"};
        std::string scene_slate{"Scene 01"};
        std::string notes;
        std::string project_file;
        std::vector<std::string> recent_projects;
    };

    struct WorkflowConfig
    {
        bool auto_queue_recorded_take{false};
        bool auto_open_edit_after_rec{false};
        bool default_hide_hud_on_rec{false};
        bool auto_save_project_on_export{true};
        float default_still_duration_sec{4.0F};
        float default_transition_sec{0.50F};
        bool default_timeline_snap{true};
        bool default_monitor_audio{true};
        bool mute_game_music{false};
        bool mute_game_voice{false};
    };

    struct WorkspaceLayoutConfig
    {
        bool has_saved_layout{false};
        float main_x{-1.0F};
        float main_y{-1.0F};
        float main_w{1260.0F};
        float main_h{850.0F};
        float record_compact_w{680.0F};
        bool record_show_takes_pane{true};
        bool show_record_live_monitor{true};
        float record_monitor_height{215.0F};
        bool popout_nle_monitor{false};
        float popout_nle_x{-1.0F};
        float popout_nle_y{-1.0F};
        float popout_nle_w{680.0F};
        float popout_nle_h{480.0F};
        bool popout_record_monitor{false};
        float popout_rec_x{-1.0F};
        float popout_rec_y{-1.0F};
        float popout_rec_w{500.0F};
        float popout_rec_h{360.0F};
        bool show_viewfinder{true};
        float viewfinder_x{-1.0F};
        float viewfinder_y{-1.0F};
        float viewfinder_w{410.0F};
        float viewfinder_h{345.0F};
    };

    struct NamedWorkspaceSlot
    {
        std::string name;
        WorkspaceLayoutConfig layout{};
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
        int ui_theme{0}; // 0=CinemaDarkStudio, 1=OriginalDevBlue, 2=MothPriestCodex, 3=MzulftOculory, 4=SolitudeProjection, 5=SovngardeSkyMap
        bool trace_logging{true};
        ExportConfig export_config{};
        StorageConfig storage_config{};
        WorkspaceLayoutConfig workspace{};
        std::array<NamedWorkspaceSlot, 3> workspace_slots{{
            NamedWorkspaceSlot{"Director", {}},
            NamedWorkspaceSlot{"Editor", {}},
            NamedWorkspaceSlot{"Dual Monitor", {}},
        }};
        ProjectConfig project_config{};
        WorkflowConfig workflow_config{};
    };

    void record_recent_project(ProjectConfig& cfg, std::string_view path);
    [[nodiscard]] std::string build_project_export_filename(
        const ProjectConfig& project,
        ExportFormat format);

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
