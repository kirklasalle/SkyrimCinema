#pragma once

#include "skyrim_cinema/audio_capture.h"
#include "skyrim_cinema/audio_playback.h"
#include "skyrim_cinema/camera_operator.h"
#include "skyrim_cinema/camera_profiles.h"
#include "skyrim_cinema/camera_rig_solver.h"
#include "skyrim_cinema/dev_scenario.h"
#include "skyrim_cinema/edit_sequence.h"
#include "skyrim_cinema/hotkey_config.h"
#include "skyrim_cinema/jkl_transport.h"
#include "skyrim_cinema/key_conflicts.h"
#include "skyrim_cinema/preflight.h"
#include "skyrim_cinema/replay_file.h"
#include "skyrim_cinema/resource_governor.h"
#include "skyrim_cinema/scc_console.h"
#include "skyrim_cinema/storage_budget.h"
#include "skyrim_cinema/video_compositor.h"
#include "skyrim_cinema/video_exporter.h"
#include "skyrim_cinema/video_player.h"
#include "skyrim_cinema/video_recorder.h"
#include "skyrim_scene_bridge.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;
struct IDXGISwapChain;

namespace skyrim_cinema
{
    struct TakeRecord
    {
        std::string id;
        std::string label;
        std::string profile_name;
        std::string profile_id;
        std::string primary_camera_id{"wide"};
        std::string mode;
        std::string status;
        std::string created_utc;
        double duration_seconds{0.0};
        std::uint64_t byte_size{0};
        std::filesystem::path manifest_path;
        std::filesystem::path mp4_path;
        std::filesystem::path replay_path;
        bool has_screplay_v2{false};
        std::uint64_t replay_frame_count{0};
        int video_width{0};
        int video_height{0};
        double video_fps{0.0};
        bool has_video{false};
        bool has_audio{false};
        bool is_still_image{false};
        std::vector<float> waveform_peaks{};
        std::unordered_map<std::string, std::filesystem::path> angle_mp4s{};
    };

    struct ExportRecord
    {
        std::string name;
        std::filesystem::path path;
        bool is_png_sequence{false};
        double duration_seconds{0.0};
        std::uint64_t byte_size{0};
        int width{0};
        int height{0};
        bool has_audio{false};
    };

    enum class RebindTarget
    {
        none = 0,
        toggle,
        rec_start,
        rec_stop,
        rec_pause,
    };

    class DirectorUI final : public ISccCommandTarget
    {
    public:
        ~DirectorUI() { shutdown(); }

        void initialize(
            const std::filesystem::path& ini_path,
            const std::filesystem::path& profiles_dir,
            const std::filesystem::path& default_export_dir,
            const std::filesystem::path& default_takes_dir);

        /// Finalizes any active recording and joins background worker threads safely prior to DLL unload.
        void shutdown() noexcept;

        void set_game_key_bindings(std::vector<GameKeyBinding> bindings);
        void set_controlmap_rescan_callback(std::function<std::vector<GameKeyBinding>()> fn);
        void set_force_reset_controls_callback(std::function<void(const char*, bool)> fn);
        void set_request_input_diag_callback(std::function<void()> fn);
        void notify_controls_reset_toast(const char* source);

        /// DX11 capture hook called cleanly BEFORE ImGui overlay compositing.
        void capture_backbuffer_if_recording(
            ID3D11Device* device,
            ID3D11DeviceContext* context,
            IDXGISwapChain* swap_chain,
            unsigned int backbuffer_w,
            unsigned int backbuffer_h);

        /// Requests/uploads active NLE monitor video frame to GPU texture before ImGui::NewFrame().
        void upload_preview_texture(ID3D11Device* device, ID3D11DeviceContext* context);

        /// Releases transient GPU staging/preview textures on DXGI ResizeBuffers.
        void on_resize_buffers() noexcept;

        /// Releases idle preview textures when panel, Pop-Out, and Blocking Mode are closed (0 MiB idle VRAM).
        void release_idle_preview_gpu() noexcept;

        /// Records a DX11 Present frame time delta and updates 1 Hz DXGI resource governor policy.
        void record_present_frame_ms(double ms) noexcept;
        void update_resource_telemetry(
            std::uint64_t vram_usage_bytes,
            std::uint64_t vram_budget_bytes,
            std::uint64_t working_set_bytes,
            std::uint64_t task_duration_us);
        void configure_stress_telemetry(
            const std::filesystem::path& csv_path,
            std::string tier_tag);
        [[nodiscard]] bool is_popout_monitor_open() const noexcept { return popout_monitor_; }
        [[nodiscard]] const GovernorPolicy& governor_policy() const noexcept { return governor_policy_; }

        /// Advances active recording clock and storage watchdog every frame (even when panel is closed).
        void tick_recording(double delta_seconds);

        /// Dispatches non-blocking SKSE game-thread task for Phase 1C actor capture & live camera rig.
        void tick_scene_bridge(SkyrimSceneBridge& bridge);

        /// Renders non-intrusive top-left HUD badge while recording, paused, low/full storage, or on toast.
        void render_hud_strip();

        /// Renders the Director panel when `panel_open` is true.
        void render(bool& panel_open, double delta_seconds);

        /// Renders an independent floating Video Monitor window when detached from Edit (NLE).
        void render_popout_monitor();

        /// Phase 2/3 Camera Operator & Live Blocking Mode: WASD rig positioning,
        /// 1st/3rd view, Lock-Off, Focus/Stop/Zoom Pulls, 3D props, and Live Viewfinder.
        [[nodiscard]] bool is_operator_mode_active() const noexcept { return op_state_.active; }
        [[nodiscard]] bool is_record_tab_active() const noexcept { return record_tab_active_; }
        [[nodiscard]] bool is_live_camera_blocking_enabled() const noexcept {
            return op_state_.active ||
                   (live_camera_preview_ &&
                    op_state_.camera_mode == PlayableCameraMode::free_rig);
        }
        [[nodiscard]] bool is_live_camera_active_any() const noexcept {
            return op_state_.active || live_camera_preview_;
        }
        [[nodiscard]] CameraViewMode operator_view_mode() const noexcept { return op_state_.view_mode; }
        void toggle_operator_mode();
        void enter_live_cam_operator_from_panel() noexcept;
        void exit_operator_mode() noexcept;
        void exit_live_cam_completely() noexcept;
        void select_operator_camera(int rig_index);
        void step_operator_controls(const CameraOperatorInput& input, double dt_sec);
        void render_live_cam_edge_glow();
        void render_3d_camera_props_overlay();
        void render_operator_preview_monitor();
        bool save_active_profile_as_custom();

        [[nodiscard]] bool is_rebinding_hotkey() const noexcept { return rebind_target_ != RebindTarget::none; }
        bool handle_hotkey_rebind(std::uint32_t vk, bool shift, bool ctrl, bool alt);
        void handle_nle_keydown(std::uint32_t vk, bool ctrl, bool k_held, bool want_text_input);

        /// Opt-in DEV scenario runner (armed from SKYRIM_CINEMA_DEV_SCENARIO).
        void arm_dev_scenario(const DevScenario& scenario);
        void on_game_loaded();

        // Recording lifecycle
        bool start_recording(std::string_view label, std::string* out_message = nullptr);
        bool stop_recording(bool interrupted_full = false, std::string* out_message = nullptr);
        bool toggle_recording_pause(std::string* out_message = nullptr);

        void sync_panel_flag(bool open) noexcept
        {
            panel_open_ref_ = open;
            if (!open) {
                timeline_drag_mode_ = TimelineDragMode::none;
                drag_clip_id_.clear();
                ruler_scrubbing_ = false;
                try {
                    audio_playback_.stop();
                } catch (...) {
                }
            }
        }
        [[nodiscard]] bool consume_requested_panel_open(bool& out_open) noexcept
        {
            if (!panel_open_request_pending_) {
                return false;
            }
            out_open = requested_panel_open_;
            panel_open_request_pending_ = false;
            return true;
        }

        [[nodiscard]] const DirectorSettings& settings() const noexcept { return settings_; }
        [[nodiscard]] const StorageStatus& storage_status() const noexcept { return storage_status_; }

        // ISccCommandTarget overrides (28 commands)
        [[nodiscard]] SccResult scc_status() override;
        [[nodiscard]] SccResult scc_set_panel_open(bool open) override;
        [[nodiscard]] SccResult scc_set_hotkey(std::string_view which, std::string_view combo) override;
        [[nodiscard]] SccResult scc_preflight(bool acknowledge) override;
        [[nodiscard]] SccResult scc_rec_start(std::string_view mode, std::string_view label) override;
        [[nodiscard]] SccResult scc_rec_stop() override;
        [[nodiscard]] SccResult scc_rec_toggle_pause() override;
        [[nodiscard]] SccResult scc_storage(std::string_view subcmd, double value_gb) override;
        [[nodiscard]] SccResult scc_list_takes() override;
        [[nodiscard]] SccResult scc_list_profiles() override;
        [[nodiscard]] SccResult scc_select_profile(std::string_view name) override;
        [[nodiscard]] SccResult scc_select_rig(std::string_view id_or_index) override;
        [[nodiscard]] SccResult scc_set_fov(double fov_deg) override;
        [[nodiscard]] SccResult scc_nle_play(double rate) override;
        [[nodiscard]] SccResult scc_nle_pause() override;
        [[nodiscard]] SccResult scc_nle_seek(double seconds) override;
        [[nodiscard]] SccResult scc_nle_step(int frames) override;
        [[nodiscard]] SccResult scc_nle_mark(std::string_view action) override;
        [[nodiscard]] SccResult scc_nle_add_cut() override;
        [[nodiscard]] SccResult scc_nle_undo() override;
        [[nodiscard]] SccResult scc_nle_redo() override;
        [[nodiscard]] SccResult scc_export_cfg(std::string_view key, std::string_view val) override;
        [[nodiscard]] SccResult scc_export_trigger() override;
        [[nodiscard]] SccResult scc_trace(std::string_view mode) override;
        [[nodiscard]] SccResult scc_reload() override;
        [[nodiscard]] SccResult scc_keys(std::string_view subcmd, std::string_view arg) override;

    private:
        enum class TimelineDragMode
        {
            none = 0,
            trim_left,
            trim_right,
            reorder,
        };

        struct PendingConflictPrompt
        {
            bool active{false};
            HotkeySlot slot{HotkeySlot::toggle};
            HotkeyBinding candidate{};
            HotkeyBinding suggested{};
            ConflictReport report{};
        };

        void render_record_tab();
        void render_edit_tab();
        void render_export_tab();
        void render_settings_tab();
        void render_storage_gauge();

        void render_media_bin(float pane_height);
        void render_video_monitor_pane(float pane_height, bool allow_popout_btn);
        void render_video_monitor_canvas(float max_w, float max_h);
        void render_clip_inspector();
        void render_visual_timeline(float timeline_height);

        void load_profiles();
        void scan_takes_directory();
        void scan_exports_directory();
        void open_exports_folder();
        void delete_export_entry(int export_index);
        void refresh_storage_status();
        void refresh_conflict_cache();
        [[nodiscard]] std::filesystem::path find_mp4_for_take(std::string_view take_id) const;
        [[nodiscard]] std::unordered_map<std::string, std::filesystem::path> build_take_mp4_map() const;
        [[nodiscard]] bool start_sequence_export(std::string* out_message = nullptr);
        [[nodiscard]] std::filesystem::path resolved_takes_dir() const;
        [[nodiscard]] std::filesystem::path resolved_export_dir() const;
        [[nodiscard]] std::filesystem::path resolved_screenshots_dir() const;
        [[nodiscard]] HotkeyBinding* hotkey_for_target(RebindTarget target) noexcept;
        [[nodiscard]] HotkeyBinding* hotkey_for_slot(HotkeySlot slot) noexcept;
        [[nodiscard]] static HotkeySlot slot_for_target(RebindTarget target) noexcept;

        void push_undo_state();
        void undo_edit();
        void redo_edit();
        void sync_sequence_transport();
        void select_source_take(int take_index);
        void insert_take_at(int take_index, std::size_t insert_pos, bool full_take = false);
        void append_marked_cut();
        void append_cut_and_continue();
        void select_monitor_camera(int rig_index);
        [[nodiscard]] std::string active_monitor_camera_id() const;
        [[nodiscard]] const CameraRig* find_rig_by_id(std::string_view camera_id) const;
        [[nodiscard]] ExportCameraSource resolve_camera_source(
            std::string_view take_id,
            std::string_view camera_id,
            bool* out_is_real_angle = nullptr) const;
        bool start_angle_pass_recording(std::string_view master_take_id,
                                        std::string_view camera_id,
                                        bool replay_actors);
        void link_take_to_camera_angle(int master_take_index,
                                       std::string_view camera_id,
                                       const std::filesystem::path& mp4_path);
        void load_replay_for_take(int take_index);
        [[nodiscard]] bool persist_take_manifest(int take_index);
        [[nodiscard]] const CameraProfile* active_profile() const noexcept;
        [[nodiscard]] static CameraProfile preflight_profile_snapshot(const CameraProfile& source);
        [[nodiscard]] const CameraRig* active_rig() const noexcept;
        void enqueue_waveform_extraction(std::string take_id, std::filesystem::path mp4_path);
        void invalidate_bg_waveform(const std::filesystem::path& mp4_path);
        void drain_bg_results();
        void bg_worker_loop();
        void split_selected_at_playhead();
        void duplicate_selected_clip();
        void delete_selected_clip();
        void delete_take_files(int take_index);
        bool rename_take_label(int take_index, std::string_view new_label);
        void open_takes_folder();
        void open_screenshots_folder();
        void request_screenshot_capture() noexcept;
        void capture_nle_monitor_screenshot();
        void add_camera_rig();
        void remove_active_camera_rig();
        void toggle_selected_rig_lock();
        void render_record_live_monitor(std::vector<CameraRig>& rigs);
        [[nodiscard]] std::size_t count_sequence_clips_for_take(std::string_view take_id) const noexcept;
        void apply_dev_scenario_to_ui();
        void apply_scenario_settings(const DevScenario& sc, bool arm_motion_on_rec);
        void capture_current_as_keyframe();
        [[nodiscard]] DevScenario build_authored_shot_scenario() const;
        bool save_authored_shot_to_library();
        void load_keyframes_into_authoring(const DevScenario& sc);
        void apply_ui_theme(int theme_id) noexcept;
        void capture_current_workspace_to_settings();
        void apply_workspace_from_settings(bool force_reapply) noexcept;
        void apply_workspace_preset(int preset_id);
        void save_workspace_to_slot(int slot_idx);
        void load_workspace_from_slot(int slot_idx);
        void sync_export_from_project(bool include_lower_third, bool force_filename);
        void apply_workflow_defaults_on_init() noexcept;
        void create_new_project_scaffold();
        void apply_project_slate_to_lower_third();
        void load_project_from_path(const std::filesystem::path& path);
        void save_project_file();
        void load_project_file();
        void save_settings_safe(const char* success_message);
        void sync_text_buffers_from_settings();
        void show_hud_toast(std::string message, double duration_seconds = 3.5);

        enum class PickerTarget
        {
            none = 0,
            export_folder,
            takes_folder,
            screenshots_folder,
            project_file,
        };
        void launch_path_picker(PickerTarget target, const std::filesystem::path& initial_dir);
        void drain_picker_result();
        void capture_cam_thumb_from_backbuffer(
            ID3D11Device* device,
            ID3D11DeviceContext* context,
            IDXGISwapChain* swap_chain) noexcept;
        void upload_cam_thumb_texture(ID3D11Device* device, ID3D11DeviceContext* context) noexcept;
        void release_cam_thumb_gpu() noexcept;

        DirectorSettings settings_{};
        std::filesystem::path ini_path_;
        std::filesystem::path profiles_dir_;
        std::filesystem::path default_export_dir_;
        std::filesystem::path default_takes_dir_;
        std::filesystem::path default_screenshots_dir_;

        std::vector<CameraProfile> profiles_;
        std::vector<CameraProfile> baseline_profiles_;
        int selected_profile_{0};
        int selected_rig_{0};

        CameraOperatorState op_state_{};
        bool record_tab_active_{true};
        bool show_record_live_monitor_{true};
        bool popout_record_monitor_{false};
        bool record_show_takes_pane_{true};
        float record_monitor_height_{215.0F};
        bool pending_screenshot_capture_{false};

        // Zero-stall GPU-to-GPU mirror of clean Skyrim backbuffer for Record Live Monitor & Viewfinder
        ID3D11Texture2D* live_view_tex_{nullptr};
        ID3D11ShaderResourceView* live_view_srv_{nullptr};
        unsigned int live_view_w_{0};
        unsigned int live_view_h_{0};
        unsigned int live_view_fmt_{0};
        std::array<std::vector<std::uint8_t>, kMaxProfileRigs> cam_thumb_rgba_{};
        int cam_thumb_w_{320};
        int cam_thumb_h_{180};
        int cam_thumb_uploaded_rig_{-1};
        bool pending_cam_thumb_capture_{false};
        int pending_cam_thumb_rig_{-1};
        ID3D11Texture2D* cam_thumb_staging_{nullptr};
        unsigned int cam_thumb_staging_w_{0};
        unsigned int cam_thumb_staging_h_{0};
        unsigned int cam_thumb_staging_fmt_{0};
        ID3D11Texture2D* cam_thumb_tex_{nullptr};
        ID3D11ShaderResourceView* cam_thumb_srv_{nullptr};

        PreflightConditions preflight_conditions_{};
        RecordingMode recording_mode_{RecordingMode::timed};
        CaptureClock capture_clock_{};
        bool recording_paused_{false};
        std::string active_take_id_;
        std::string active_take_label_;
        std::filesystem::path active_take_mp4_;
        std::uint64_t active_take_bytes_{0};
        double active_take_partial_sec_{0.0};
        int next_take_number_{1};
        int capture_res_preset_{1}; // 0=Native, 1=1080p, 2=720p
        unsigned int last_backbuffer_w_{1920};
        unsigned int last_backbuffer_h_{1080};

        std::vector<TakeRecord> takes_;
        int selected_source_take_{-1}; // -1 = synthetic demo-take-01
        std::vector<ExportRecord> exports_;
        std::string pending_delete_export_name_;
        bool last_export_was_running_{false};
        char title_overlay_buf_[128]{};
        char title_subtitle_buf_[128]{};
        bool show_title_preview_{true};

        StorageStatus storage_status_{};
        double storage_poll_accum_{0.0};
        bool full_alert_latched_{false};

        JklTransport source_transport_{};
        JklTransport sequence_transport_{};
        EditSequence sequence_{};
        std::vector<std::vector<EditClip>> undo_stack_;
        std::vector<std::vector<EditClip>> redo_stack_;
        int selected_clip_{-1};
        int next_clip_number_{1};
        bool preview_sequence_mode_{false};

        // Pro Graphical NLE state
        int monitor_size_preset_{1}; // 0=Compact, 1=Medium, 2=Large
        bool popout_monitor_{false};
        bool show_safe_guides_{true};
        bool show_thirds_guide_{false};
        bool show_golden_guide_{false};
        int golden_guide_rotation_{0}; // 0=0 deg, 1=90 deg, 2=180 deg, 3=270 deg (CW)
        float timeline_zoom_px_per_sec_{45.0F};
        bool timeline_snap_{true};
        TimelineDragMode timeline_drag_mode_{TimelineDragMode::none};
        std::string drag_clip_id_;
        Timestamp drag_initial_in_{};
        Timestamp drag_initial_out_{};
        float drag_start_mouse_x_{0.0F};
        std::size_t drag_target_index_{0};
        bool ruler_scrubbing_{false};

        // Embedded Stage 2 Media Foundation engine
        GameAudioCapture audio_capture_{};
        AudioPlaybackEngine audio_playback_{};
        VideoRecorder video_recorder_{};
        VideoPlayer video_player_{};
        VideoExporter video_exporter_{};
        ReplayCaptureSession replay_session_{};
        ReplayBuffer loaded_replay_buffer_{};
        ReplayFileHeader loaded_replay_header_{};
        std::string loaded_replay_take_id_;
        bool live_camera_preview_{false};
        bool live_cut_on_cam_switch_{true};
        bool reshoot_angle_active_{false};
        bool reshoot_replay_actors_{false};
        std::string reshoot_master_take_id_;
        std::string reshoot_target_camera_id_;
        double reshoot_target_duration_sec_{0.0};
        LiveTelemetrySnapshot live_telemetry_{};
        bool overwrite_existing_export_{false};
        float monitor_volume_{1.0F};
        bool monitor_muted_{false};

        // Assigned-key conflict analysis & interactive resolution
        std::vector<GameKeyBinding> game_key_bindings_;
        std::function<std::vector<GameKeyBinding>()> rescan_controlmap_fn_;
        std::function<void(const char*, bool)> force_reset_controls_fn_;
        std::function<void()> request_input_diag_fn_;
        std::vector<ConflictReport> slot_conflict_reports_;
        PendingConflictPrompt conflict_prompt_{};

        RebindTarget rebind_target_{RebindTarget::none};
        char export_folder_buf_[512]{};
        char export_filename_buf_[256]{"SkyrimCinemaExport.mp4"};
        char takes_folder_buf_[512]{};
        char screenshots_folder_buf_[512]{};
        char project_path_buf_[512]{};
        char project_name_buf_[128]{};
        char director_name_buf_[96]{};
        char scene_slate_buf_[96]{};
        char project_notes_buf_[256]{};
        char custom_profile_name_buf_[128]{};
        char rig_label_buf_[128]{};
        int rig_label_synced_profile_{-1};
        int rig_label_synced_rig_{-1};
        char media_filter_buf_[128]{};
        char take_label_buf_[128]{};
        std::string pending_delete_take_id_;
        std::string renaming_take_id_;
        char rename_label_buf_[128]{};
        std::string status_banner_;

        std::string hud_toast_;
        double hud_toast_timer_{0.0};

        bool panel_open_ref_{false};
        bool panel_open_request_pending_{false};
        bool requested_panel_open_{false};

        std::uint64_t capture_session_gen_{0};
        bool pending_replay_discontinuity_{false};
        double typing_poll_accum_{0.0};
        double live_cam_elapsed_sec_{0.0};
        std::uint64_t takes_gen_{1};
        std::uint64_t sequence_gen_{1};
        std::uint64_t synced_audio_takes_gen_{0};
        std::uint64_t synced_audio_sequence_gen_{0};

        // Async Windows file/folder picker state (off Present thread)
        std::atomic<bool> picker_open_{false};
        std::atomic<unsigned long> picker_tid_{0};
        std::mutex picker_mutex_{};
        PickerTarget picker_done_target_{PickerTarget::none};
        std::string picker_done_path_{};
        std::thread picker_thread_{};

        // Background async storage & waveform worker (keeps Present non-blocking)
        struct WaveformJob {
            std::string take_id;
            std::filesystem::path mp4_path;
        };
        struct WaveformResult {
            std::string take_id;
            std::filesystem::path mp4_path;
            std::vector<float> peaks;
        };
        struct ScreenshotJob {
            RgbaFrame frame;
            std::filesystem::path output_dir;
        };
        struct ScreenshotResult {
            bool ok{false};
            std::filesystem::path path;
            std::string error;
        };
        std::mutex bg_mutex_{};
        std::condition_variable bg_cv_{};
        std::thread bg_worker_{};
        bool bg_started_{false};
        bool bg_stop_{false};
        bool bg_storage_req_{false};
        std::filesystem::path bg_storage_takes_dir_{};
        double bg_max_storage_gb_{10.0};
        double bg_min_free_gb_{2.0};
        bool bg_storage_ready_{false};
        StorageStatus bg_storage_result_{};
        std::deque<WaveformJob> bg_waveform_queue_{};
        std::vector<WaveformResult> bg_waveform_results_{};
        std::filesystem::path bg_active_waveform_path_{};
        std::deque<ScreenshotJob> bg_screenshot_queue_{};
        std::vector<ScreenshotResult> bg_screenshot_results_{};
        std::filesystem::path bg_stress_csv_path_{};
        std::vector<std::string> bg_stress_csv_lines_{};

        // Opt-in programmatic DEV scenario runner & Shot Library state
        std::vector<DevScenario> shot_library_{};
        int shot_cat_filter_{0}; // 0=All, 1=Scale, 2=Moves, 3=Lens, 4=POV & Special, 5=Multi-Cam
        int selected_shot_index_{-1};
        bool dev_scenario_armed_{false};
        DevScenario dev_scenario_{};
        bool dev_scenario_applied_{false};
        std::array<CameraRig, kMaxProfileRigs> dev_rec_baselines_{};
        bool dev_rec_has_baselines_{false};
        int pending_one_shot_pov_cmd_{0}; // 0=none, 1=first_person, 2=third_person
        std::string last_dev_pov_snap_{};
        bool dev_fast_damping_{false};
        std::vector<DevScenarioKeyframe> authored_keyframes_{};
        CameraRig authored_kf_baseline_{};
        bool has_authored_kf_baseline_{false};
        float kf_next_time_sec_{0.0F};
        int kf_easing_idx_{0};
        int kf_pov_snap_idx_{0};
        int kf_category_idx_{1};
        char custom_shot_name_buf_[128]{};
        float kf_preview_scrub_sec_{0.0F};

        // Precision Resource Governor & Stress Telemetry CSV state
        ResourceGovernor resource_governor_{};
        GovernorPolicy governor_policy_{};
        ResourceSample last_resource_sample_{};
        std::filesystem::path stress_telemetry_path_{};
        std::string stress_tier_tag_{"tier0"};
        bool stress_telemetry_header_written_{false};
        std::chrono::steady_clock::time_point stress_telemetry_start_{};

        // UI Theme, Tab Handoff & Premiere/Avid-style Save Workspace tracking
        int applied_ui_theme_{-1};
        int pending_tab_select_{-1}; // 0=Record, 1=Edit, 2=Export, 3=Settings
        int pending_settings_subtab_{-1}; // 0=Project, 1=Workspace, 2=Workflow, 3=Hotkeys, 4=System
        int last_active_tab_{0};
        char workspace_slot_name_bufs_[3][48]{};
        float record_expanded_width_{1260.0F};
        float pending_main_win_w_{-1.0F};
        float pending_main_win_h_{-1.0F};
        float pending_main_win_x_{-1.0F};
        float pending_main_win_y_{-1.0F};
        bool pending_apply_popout_nle_rect_{false};
        bool pending_apply_popout_rec_rect_{false};
        bool pending_apply_viewfinder_rect_{false};
        float cur_main_x_{-1.0F};
        float cur_main_y_{-1.0F};
        float cur_main_w_{1260.0F};
        float cur_main_h_{850.0F};
        float cur_pop_nle_x_{-1.0F};
        float cur_pop_nle_y_{-1.0F};
        float cur_pop_nle_w_{680.0F};
        float cur_pop_nle_h_{480.0F};
        float cur_pop_rec_x_{-1.0F};
        float cur_pop_rec_y_{-1.0F};
        float cur_pop_rec_w_{500.0F};
        float cur_pop_rec_h_{360.0F};
        float cur_vf_x_{-1.0F};
        float cur_vf_y_{-1.0F};
        float cur_vf_w_{410.0F};
        float cur_vf_h_{345.0F};
    };
} // namespace skyrim_cinema
