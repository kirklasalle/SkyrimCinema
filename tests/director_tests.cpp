#include "skyrim_cinema/preflight.h"
#include "skyrim_cinema/audio_playback.h"
#include "skyrim_cinema/camera_operator.h"
#include "skyrim_cinema/camera_rig_solver.h"
#include "skyrim_cinema/dev_scenario.h"
#include "skyrim_cinema/edit_sequence.h"
#include "skyrim_cinema/hotkey_config.h"
#include "skyrim_cinema/jkl_transport.h"
#include "skyrim_cinema/key_conflicts.h"
#include "skyrim_cinema/replay_file.h"
#include "skyrim_cinema/resource_governor.h"
#include "skyrim_cinema/scc_console.h"
#include "skyrim_cinema/storage_budget.h"
#include "skyrim_cinema/video_compositor.h"
#include "skyrim_cinema/video_exporter.h"
#include "skyrim_cinema/video_player.h"
#include "skyrim_cinema/video_recorder.h"
#include "skyrim_cinema/vr_simulcam.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <thread>
#include <unordered_map>

using namespace skyrim_cinema;
using namespace std::chrono_literals;

namespace
{
    void require(bool condition, const char* message)
    {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    template <class Action>
    void rejects(Action action)
    {
        bool rejected{};
        try {
            action();
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "Invalid operation must report an error.");
    }

    PreflightConditions ready_conditions()
    {
        PreflightConditions result;
        result.runtime_supported = true;
        result.dependencies_ready = true;
        result.capture_adapter_ready = true;
        result.gameplay_active = true;
        result.anchors_resolved = true;
        result.locations_supported = true;
        result.storage_writable = true;
        result.storage_budget_available = true;
        result.buffer_ready = true;
        result.camera_motion_supported = true;
        result.limitations_acknowledged = true;
        result.actors = {1, 2};
        return result;
    }

    void profiles(const std::filesystem::path& directory)
    {
        const auto builtins = builtin_profiles();
        require(builtins.size() == 6, "Expected six built-in profiles.");
        for (const auto& profile : builtins) {
            validate_profile(profile);
            const auto path = directory / (profile.id + ".json");
            save_profile(profile, path);
            const auto loaded = load_profile(path);
            require(loaded.id == profile.id && loaded.rigs.size() == 2 &&
                    loaded.rigs[0].id == "camera-1" && loaded.rigs[0].role == "Camera 1" &&
                    loaded.rigs[1].id == "camera-2" && loaded.rigs[1].role == "Camera 2",
                    "Built-in 2-camera round trip failed.");
            const auto copy = custom_copy(loaded, "custom-" + profile.id, "Edited profile");
            require(!copy.builtin, "Custom copies must be editable.");
            auto edited = copy;
            edited.rigs[0].fov_degrees = 42;
            edited.rigs[0].offset.x = 123;
            const auto custom_path = directory / (copy.id + ".json");
            save_profile(edited, custom_path, SaveMode::create_new);
            rejects([&]() { save_profile(edited, custom_path, SaveMode::create_new); });
            const auto reloaded = load_profile(custom_path);
            require(reloaded.rigs[0].fov_degrees == 42 && reloaded.rigs[0].offset.x == 123,
                    "Custom edits must persist.");
            require(load_profile(path).rigs[0].fov_degrees == profile.rigs[0].fov_degrees,
                    "Custom edits must not change built-in templates.");
            edited.rigs[0].fov_degrees = 43;
            save_profile(edited, custom_path, SaveMode::replace_existing);
            require(load_profile(custom_path).rigs[0].fov_degrees == 43, "Atomic replacement failed.");
        }
        auto invalid = builtins[0];
        invalid.rigs[0].fov_degrees = 30;
        rejects([&]() { validate_profile(invalid); });
        auto custom = custom_copy(builtins[0], "my-scene", "My scene");
        auto snapshot = custom;
        custom.rigs[0].offset.x = 999;
        require(snapshot.rigs[0].offset.x != 999, "Profile snapshots must not alias edited profiles.");
        rejects([&]() { (void)custom_copy(builtins[0], "dialogue", "Bad copy"); });
        auto empty = custom;
        empty.rigs.clear();
        rejects([&]() { validate_profile(empty); });
        auto bad_fov = custom;
        bad_fov.rigs[0].fov_degrees = 180;
        rejects([&]() { validate_profile(bad_fov); });
        custom.rigs.push_back(custom.rigs[0]);
        rejects([&]() { validate_profile(custom); });
        custom.rigs.pop_back();
        custom.rigs[1].id = custom.rigs[0].id;
        rejects([&]() { validate_profile(custom); });
        custom.rigs[1].id = "different";
        custom.rigs[0].offset.x = std::numeric_limits<float>::infinity();
        rejects([&]() { validate_profile(custom); });

        // Out-of-bounds transforms and unsafe text / control characters must fail validation.
        auto huge_offset = snapshot;
        huge_offset.rigs[0].offset.x = kMaxProfileOffsetUnits + 1.0F;
        rejects([&]() { validate_profile(huge_offset); });
        auto huge_rotation = snapshot;
        huge_rotation.rigs[0].rotation_degrees.z = kMaxProfileRotationDegrees + 1.0F;
        rejects([&]() { validate_profile(huge_rotation); });
        auto escape_name = snapshot;
        escape_name.name = "Scene\x1b[31m";
        rejects([&]() { validate_profile(escape_name); });
        auto newline_role = snapshot;
        newline_role.rigs[0].role = "Wide\nShot";
        rejects([&]() { validate_profile(newline_role); });
        auto blank_name = snapshot;
        blank_name.name = "   \t ";
        rejects([&]() { validate_profile(blank_name); });
        auto invalid_utf8 = snapshot;
        invalid_utf8.notes = std::string(1, static_cast<char>(0xff));
        rejects([&]() { validate_profile(invalid_utf8); });
        rejects([&]() { save_profile(invalid_utf8, directory / "bad-encoding.json"); });

        const auto malformed = directory / "malformed.json";
        { std::ofstream file(malformed); file << "{\"id\":\"a\",\"id\":\"b\"}"; }
        rejects([&]() { (void)load_profile(malformed); });
        { std::ofstream file(malformed); file << "{"; }
        rejects([&]() { (void)load_profile(malformed); });
        { std::ofstream file(malformed); file << std::string(kMaxProfileBytes + 1, ' '); }
        rejects([&]() { (void)load_profile(malformed); });
        rejects([&]() { (void)load_profile(directory / "missing.json"); });
        const auto existing = directory / "dialogue.json";
        std::ifstream input(existing, std::ios::binary);
        const std::string valid_json{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
        input.close();
        const auto rejects_change = [&](const std::string& from, const std::string& to) {
            auto changed = valid_json;
            const auto at = changed.find(from);
            require(at != std::string::npos, "JSON test fixture member missing.");
            changed.replace(at, from.size(), to);
            { std::ofstream file(malformed); file << changed; }
            rejects([&]() { (void)load_profile(malformed); });
        };
        rejects_change("\"schema_version\": 1", "\"schema_version\": 2");
        rejects_change("\"rotation_units\": \"degrees\"", "\"rotation_units\": \"radians\"");
        rejects_change("\"builtin\": true", "\"builtin\": \"true\"");
        rejects_change("\"schema_version\": 1", "\"unexpected\": 0, \"schema_version\": 1");
        rejects_change("\"fov_degrees\": 70.0", "\"fov_degrees\": \"70\"");
        rejects_change("\"motion\": \"follow\"", "\"motion\": \"invalid-motion\"");
        rejects_change("\"offset\": [\n        0.0,", "\"offset\": [\n        1e308,");
        rejects_change("\"notes\":", "\"notes\": " + std::string(32, '[') + "0" + std::string(32, ']') + ", \"duplicate_notes\":");
        rejects([&]() { save_profile(custom, existing); });
        require(load_profile(existing).builtin, "A failed edit must not replace an existing valid file.");
        require(SetFileAttributesW(existing.c_str(), FILE_ATTRIBUTE_READONLY) != 0,
                "Cannot set up a readonly replacement test.");
        rejects([&]() { save_profile(builtins[0], existing); });
        require(SetFileAttributesW(existing.c_str(), FILE_ATTRIBUTE_NORMAL) != 0,
                "Cannot reset the readonly replacement test.");
        require(load_profile(existing).id == builtins[0].id, "A failed write must preserve the original.");
        rejects([&]() { save_profile(builtins[0], directory / "missing-directory" / "profile.json"); });
        for (const auto& item : std::filesystem::directory_iterator(directory)) {
            require(item.path().filename().string().find(".tmp-") == std::string::npos,
                    "Successful writes must not leave temporary files.");
        }
    }

    void preflight_and_clock()
    {
        const auto profile = builtin_profiles()[0];
        auto conditions = ready_conditions();
        const auto initial_report = run_preflight(profile, conditions);
        require(initial_report.ready(), "Valid preflight must pass.");
        require(initial_report.estimated_storage_bytes > 0 && !initial_report.recording_scope.empty(),
                "Preflight report must expose storage estimate and recording scope.");
        bool PreflightConditions::* const fields[]{
            &PreflightConditions::runtime_supported, &PreflightConditions::dependencies_ready,
            &PreflightConditions::capture_adapter_ready, &PreflightConditions::gameplay_active,
            &PreflightConditions::anchors_resolved, &PreflightConditions::locations_supported,
            &PreflightConditions::storage_writable, &PreflightConditions::storage_budget_available,
            &PreflightConditions::buffer_ready, &PreflightConditions::limitations_acknowledged};
        for (const auto member : fields) {
            conditions = ready_conditions();
            conditions.*member = false;
            require(!run_preflight(profile, conditions).ready(), "Missing preflight prerequisite must block Start.");
        }
        conditions = ready_conditions();
        conditions.limitations_acknowledged = false;
        require(!run_preflight(profile, conditions).warnings.empty(),
                "Unacknowledged limitations must populate warnings alongside blocking error.");
        conditions = ready_conditions();
        conditions.operation_in_progress = true;
        require(!run_preflight(profile, conditions).ready(), "Busy recorder must block Start.");
        conditions = ready_conditions();
        conditions.actors = {1, 1};
        require(!run_preflight(profile, conditions).ready(), "Duplicate actors must block Start.");
        conditions.actors = {0};
        require(!run_preflight(profile, conditions).ready(), "Actor zero must block Start.");
        conditions.actors = {};
        require(!run_preflight(profile, conditions).ready(), "No actors must block Start.");
        conditions.actors = {1, 2, 3, 4, 5};
        require(!run_preflight(profile, conditions).ready(), "Too many actors must block Start.");
        auto actor_b_profile = custom_copy(profile, "dialogue-two-actors", "Dialogue Two Actors");
        actor_b_profile.rigs[1].anchor = "actor_b";
        conditions.actors = {1};
        require(!run_preflight(actor_b_profile, conditions).ready(),
                "Profile using actor_b must block Start when fewer than 2 actors are selected.");
        conditions = ready_conditions();
        conditions.camera_motion_supported = false;
        const auto motion_blocked = run_preflight(builtin_profiles()[2], conditions);
        require(!motion_blocked.ready() && !motion_blocked.warnings.empty(),
                "Unsupported motion must block Start and record motion warning.");

        conditions = ready_conditions();
        const auto report = run_preflight(profile, conditions);
        CaptureClock clock;
        // Default-constructed PreflightReport must never be accepted.
        const PreflightReport forged_report;
        require(!forged_report.ready(), "Default-constructed preflight report must not be ready.");
        rejects([&]() { clock.start(forged_report, RecordingMode::timed); });
        rejects([&]() { clock.start(run_preflight(profile, {}), RecordingMode::timed); });
        require(!clock.recording() && clock.elapsed() == 0us, "Failed preflight must not start the clock.");

        clock.start(report, RecordingMode::timed);
        rejects([&]() { clock.start(report, RecordingMode::timed); });
        clock.advance(0us);
        require(clock.elapsed() == 0us, "Paused time must not advance capture.");
        rejects([&]() { clock.advance(-1us); });
        clock.advance(1199s);
        require(clock.recording(), "Timed capture must remain active before the limit.");
        clock.advance(2s);
        require(!clock.recording() && clock.take_pending() && clock.elapsed() == 1200s,
                "Timed capture must stop exactly at 20 minutes even after a long update.");
        rejects([&]() { clock.advance(1us); });
        rejects([&]() { clock.start(report, RecordingMode::timed); });
        clock.acknowledge_finalized();
        // Reusing a consumed PreflightReport must be rejected.
        rejects([&]() { clock.start(report, RecordingMode::rolling); });

        const auto rolling_report = run_preflight(profile, conditions);
        clock.start(rolling_report, RecordingMode::rolling);
        clock.advance(1320s);
        require(clock.recording() && clock.elapsed() == 1320s, "Rolling capture must continue past 20 minutes.");
        clock.stop();
        require(clock.take_pending(), "Stopped capture must await finalization.");
        clock.acknowledge_finalized();
        rejects([&]() { clock.acknowledge_finalized(); });

        // Partial interruption & finalization failure recovery transitions.
        const auto partial_report = run_preflight(profile, conditions);
        clock.start(partial_report, RecordingMode::timed);
        clock.advance(10s);
        clock.interrupt_partial();
        require(clock.state() == CaptureState::interrupted_partial && clock.take_pending(),
                "Interrupted capture must expose interrupted_partial state.");
        clock.fail_finalization();
        require(clock.state() == CaptureState::failed_finalization && !clock.take_pending(),
                "Failed finalization must enter failed_finalization.");
        rejects([&]() { clock.start(run_preflight(profile, conditions), RecordingMode::timed); });
        clock.reset_after_failure();
        require(clock.state() == CaptureState::idle, "Reset after failure must return clock to idle.");
    }

    void edit_sequence()
    {
        EditSequence sequence;
        require(!sequence.sample(0us), "An empty sequence has no source frame.");
        const EditClip first{"first", "take-a", 60s, 10s, 20s, "wide"};
        sequence.append(first);
        sequence.append({"second", "take-a", 60s, 30s, 35s, "close-up"});
        require(sequence.duration() == 15s, "Sequence duration must sum trimmed excerpts.");
        auto selected = sequence.sample(0us);
        require(selected && selected->source_time == 10s && selected->clip_id == "first",
                "Sequence start must map to source In.");
        selected = sequence.sample(10s);
        require(selected && selected->source_time == 30s && selected->clip_id == "second",
                "A cut boundary belongs to the next clip, not the preceding Out.");
        require(!sequence.sample(15s), "Sequence Out is exclusive.");
        sequence.move("second", 0);
        require(sequence.sample(0us)->camera_id == "close-up", "Reorder must move the camera/shot reference.");
        sequence.move("second", 1);
        require(sequence.sample(0us)->clip_id == "first", "Reorder must work in both directions.");
        sequence.trim("first", 12s, 18s);
        require(sequence.duration() == 11s && first.source_in == 10s,
                "Trim must change the sequence, not the source clip.");
        const auto before = sequence.duration();
        rejects([&]() { sequence.trim("first", 20s, 10s); });
        rejects([&]() { sequence.trim("first", 0s, 61s); });
        rejects([&]() { sequence.append(first); });
        rejects([&]() { sequence.append({"third", "take-a", 120s, 0s, 5s, "wide"}); });
        rejects([&]() { sequence.append({"../bad", "take-a", 60s, 0s, 5s, "wide"}); });
        rejects([&]() { sequence.append({"third", "../take", 60s, 0s, 5s, "wide"}); });
        rejects([&]() { sequence.append({"third", "take-a", 60s, 0s, 5s, "bad cam"}); });
        rejects([&]() { sequence.move("first", 2); });
        rejects([&]() { sequence.remove("missing"); });
        rejects([&]() { (void)sequence.sample(-1us); });
        require(sequence.duration() == before, "Rejected edits must not change the sequence.");
        sequence.remove("first");
        require(sequence.duration() == 5s && sequence.clips().size() == 1,
                "Remove affects only the selected occurrence.");
        rejects([&]() { sequence.append({"bad", "take", 10s, 0s, 0s, "wide"}); });
        rejects([&]() { sequence.append({"bad", "", 10s, 0s, 1s, "wide"}); });

        // Indexed O(log N) boundary sampling across 50 clips.
        EditSequence indexed;
        for (int i = 0; i < 50; ++i) {
            indexed.append({"clip-" + std::to_string(i), "take-multi", 100s,
                            std::chrono::seconds{i}, std::chrono::seconds{i + 1}, "wide"});
        }
        require(indexed.duration() == 50s, "50 one-second clips must sum to 50s.");
        const auto mid_clip = indexed.sample(37s + 500ms);
        require(mid_clip && mid_clip->clip_id == "clip-37" && mid_clip->source_time == 37s + 500ms,
                "Indexed sampling must resolve clip 37 accurately.");

        EditSequence overflow;
        const Timestamp maximum{(std::numeric_limits<Timestamp::rep>::max)()};
        overflow.append({"long", "take", maximum, 0us, maximum, "wide"});
        rejects([&]() { overflow.append({"extra", "take", 1us, 0us, 1us, "wide"}); });
        require(overflow.duration() == maximum, "Duration overflow must not mutate the sequence.");
    }

    void jkl_and_hotkey_config(const std::filesystem::path& directory)
    {
        JklTransport transport;
        transport.set_duration(60s);
        require(transport.direction() == ShuttleDirection::paused && transport.rate() == 0.0,
                "Transport must start paused.");

        transport.press_l(false);
        require(transport.rate() == 1.0 && transport.status_label() == "FWD 1x", "L must start +1x.");
        transport.press_l(false);
        require(transport.rate() == 2.0 && transport.status_label() == "FWD 2x", "L x2 must step to +2x.");
        transport.press_l(false);
        require(transport.rate() == 4.0, "L x3 must step to +4x.");
        transport.press_l(false);
        require(transport.rate() == 8.0, "L x4 must clamp at +8x.");
        transport.press_l(false);
        require(transport.rate() == 8.0, "L x5 must remain at +8x.");

        transport.advance(2.0);
        require(transport.playhead() == 16s, "Advance at 8x for 2s must move 16s.");

        transport.press_k();
        require(transport.direction() == ShuttleDirection::paused && transport.rate() == 0.0,
                "K must pause immediately.");

        transport.press_j(false);
        require(transport.rate() == -1.0 && transport.status_label() == "REV 1x", "J must start -1x.");
        transport.press_j(false);
        require(transport.rate() == -2.0, "J x2 must step to -2x.");
        transport.press_j(false);
        require(transport.rate() == -4.0, "J x3 must step to -4x.");
        transport.press_j(false);
        require(transport.rate() == -8.0, "J x4 must step to -8x.");
        transport.advance(5.0);
        require(transport.playhead() == 0us && transport.direction() == ShuttleDirection::paused,
                "Reverse advance past 0 must clamp and auto-pause.");

        transport.seek(10s);
        transport.press_l(true);
        require(transport.rate() == 0.25 && transport.status_label() == "JOG +0.25x",
                "K+L must jog +0.25x.");
        transport.press_j(true);
        require(transport.rate() == -0.25 && transport.status_label() == "JOG -0.25x",
                "K+J must jog -0.25x.");

        transport.step_frames(30, 30.0);
        require(transport.direction() == ShuttleDirection::paused && transport.playhead() == 11s,
                "Stepping 30 frames at 30fps must advance 1s and pause.");
        transport.step_frames(-15, 30.0);
        require(transport.playhead() == 10s + 500ms, "Negative step must move backward.");

        transport.mark_in();
        transport.seek(25s);
        transport.mark_out();
        require(transport.mark_in_time() == 10s + 500ms && transport.mark_out_time() == 25s,
                "In/Out markers must record playhead positions.");

        transport.seek(60s);
        transport.toggle_play_pause();
        require(transport.playhead() == 0us && transport.rate() == 1.0,
                "Play from end must wrap to 0 and start +1x.");
        transport.advance(60.0);
        require(transport.playhead() == 60s && transport.direction() == ShuttleDirection::paused,
                "Forward advance to duration must clamp and auto-pause.");

        // Hotkey parsing, formatting, and INI persistence.
        const auto default_hk = parse_hotkey("Shift+F8");
        require(format_hotkey(default_hk) == "Shift+F8", "Shift+F8 round trip failed.");
        require(matches_hotkey(default_hk, VK_F8, true, false, false), "Shift+F8 must match.");
        require(!matches_hotkey(default_hk, VK_F8, false, false, false), "Unmodified F8 must not match.");

        const auto chord = parse_hotkey("ctrl + shift + c");
        require(format_hotkey(chord) == "Ctrl+Shift+C", "Normalized chord formatting failed.");
        const auto disabled = parse_hotkey("Disabled");
        require(!disabled.enabled && format_hotkey(disabled) == "Disabled", "Disabled hotkey failed.");
        rejects([&]() { (void)parse_hotkey(""); });
        rejects([&]() { (void)parse_hotkey("Shift"); });
        rejects([&]() { (void)parse_hotkey("Escape"); });

        // Numpad hotkey support.
        const auto np7 = parse_hotkey("NumPad7");
        require(format_hotkey(np7) == "NumPad7" && np7.vk_code == VK_NUMPAD7 && !np7.shift,
                "NumPad7 parsing/formatting failed.");
        require(format_hotkey(parse_hotkey("np9")) == "NumPad9", "np9 alias failed.");

        DirectorSettings settings;
        require(settings.trace_logging, "Trace logging must default to enabled for diagnostics.");
        require(format_hotkey(settings.rec_start_hotkey) == "Shift+F6", "Default Start Rec hotkey must be Shift+F6.");
        require(format_hotkey(settings.rec_stop_hotkey) == "Shift+F10", "Default Stop Rec hotkey must be Shift+F10.");
        require(format_hotkey(settings.rec_pause_hotkey) == "Shift+F7", "Default Pause Rec hotkey must be Shift+F7.");

        // Legacy v1 Shift+R/S/P INI auto-migration test.
        const auto v1_ini = directory / "LegacyV1.ini";
        {
            std::ofstream out(v1_ini, std::ios::binary | std::ios::trunc);
            out << "[Controls]\r\nToggleHotkey=Shift+F8\r\nRecordStartHotkey=Shift+R\r\n"
                << "RecordStopHotkey=Shift+S\r\nRecordPauseHotkey=Shift+P\r\n";
        }
        const auto migrated = load_director_settings(v1_ini);
        require(migrated.controls_schema_version == 2 &&
                format_hotkey(migrated.rec_start_hotkey) == "Shift+F6" &&
                format_hotkey(migrated.rec_stop_hotkey) == "Shift+F10" &&
                format_hotkey(migrated.rec_pause_hotkey) == "Shift+F7",
                "Legacy Shift+R/S/P INI must auto-migrate to clean Function-Key defaults.");
        settings.toggle_hotkey = chord;
        settings.rec_start_hotkey = parse_hotkey("Ctrl+F9");
        settings.rec_stop_hotkey = parse_hotkey("Ctrl+F10");
        settings.rec_pause_hotkey = parse_hotkey("Alt+P");
        settings.panel_opacity = 0.75F;
        settings.trace_logging = false;
        settings.storage_config.max_storage_gb = 25.5;
        settings.storage_config.min_free_disk_gb = 4.25;
        settings.storage_config.takes_folder = "D:\\Takes\\Whiterun";
        settings.export_config.format = ExportFormat::png_sequence;
        settings.export_config.preset = QualityPreset::high_quality;
        settings.export_config.width = 3840;
        settings.export_config.height = 2160;
        settings.export_config.fps = 60;
        settings.export_config.include_game_audio = false;
        settings.export_config.output_folder = "D:\\Exports\\Whiterun";

        const auto ini_path = directory / "SkyrimCinema.ini";
        save_director_settings(settings, ini_path);
        const auto reloaded = load_director_settings(ini_path);
        require(format_hotkey(reloaded.toggle_hotkey) == "Ctrl+Shift+C", "INI hotkey did not persist.");
        require(format_hotkey(reloaded.rec_start_hotkey) == "Ctrl+F9", "INI RecordStartHotkey did not persist.");
        require(format_hotkey(reloaded.rec_stop_hotkey) == "Ctrl+F10", "INI RecordStopHotkey did not persist.");
        require(format_hotkey(reloaded.rec_pause_hotkey) == "Alt+P", "INI RecordPauseHotkey did not persist.");
        require(std::abs(reloaded.panel_opacity - 0.75F) < 0.01F, "INI opacity did not persist.");
        require(!reloaded.trace_logging, "INI TraceLogging=0 did not persist.");
        require(std::abs(reloaded.storage_config.max_storage_gb - 25.5) < 0.01 &&
                std::abs(reloaded.storage_config.min_free_disk_gb - 4.25) < 0.01 &&
                reloaded.storage_config.takes_folder == "D:\\Takes\\Whiterun",
                "INI storage settings did not persist.");
        require(reloaded.export_config.format == ExportFormat::png_sequence &&
                reloaded.export_config.preset == QualityPreset::high_quality &&
                reloaded.export_config.width == 3840 &&
                reloaded.export_config.height == 2160 &&
                reloaded.export_config.fps == 60 &&
                !reloaded.export_config.include_game_audio &&
                reloaded.export_config.output_folder == "D:\\Exports\\Whiterun",
                "INI export settings did not persist.");

        const auto nan_ini = directory / "NaNSettings.ini";
        {
            std::ofstream out(nan_ini, std::ios::binary | std::ios::trunc);
            out << "[UI]\r\nPanelOpacity=nan\r\n"
                << "[Storage]\r\nMaxStorageGB=inf\r\nMinFreeDiskGB=-nan\r\n"
                << "[Export]\r\nMasterFadeInSec=nan\r\nMasterFadeOutSec=inf\r\nTitleDurationSec=nan\r\n"
                << "TitleStartSec=inf\r\nTitleFadeSec=-nan\r\nTitleOffsetXPct=nan\r\n"
                << "TitleOffsetYPct=inf\r\nTitleScale=nan\r\nTitleBoxOpacity=inf\r\n";
        }
        const auto safe_nan = load_director_settings(nan_ini);
        require(std::isfinite(safe_nan.panel_opacity) &&
                std::isfinite(safe_nan.storage_config.max_storage_gb) &&
                std::isfinite(safe_nan.storage_config.min_free_disk_gb) &&
                std::isfinite(safe_nan.export_config.master_fade_in_sec) &&
                std::isfinite(safe_nan.export_config.master_fade_out_sec) &&
                std::isfinite(safe_nan.export_config.title_duration_sec) &&
                std::isfinite(safe_nan.export_config.title_start_sec) &&
                std::isfinite(safe_nan.export_config.title_fade_sec) &&
                std::isfinite(safe_nan.export_config.title_offset_x_pct) &&
                std::isfinite(safe_nan.export_config.title_offset_y_pct) &&
                std::isfinite(safe_nan.export_config.title_scale) &&
                std::isfinite(safe_nan.export_config.title_box_opacity),
                "Non-finite INI float values must fall back cleanly to finite defaults.");

        require(translate_vk_to_text_utf16('A', false, false) == u"a",
                "Lowercase 'a' translation must match.");
        require(translate_vk_to_text_utf16('A', true, false) == u"A",
                "Shift uppercase 'A' translation must match.");
        require(translate_vk_to_text_utf16('A', false, true) == u"A",
                "CapsLock uppercase 'A' translation must match.");
        require(translate_vk_to_text_utf16(VK_SPACE, false, false) == u" ",
                "Spacebar translation must yield ASCII space.");
        require(translate_vk_to_text_utf16('5', false, false) == u"5",
                "Digit '5' translation must match.");
        require(translate_vk_to_text_utf16(VK_OEM_PERIOD, false, false) == u".",
                "OEM period translation must yield '.'.");
        require(translate_vk_to_text_utf16(VK_OEM_MINUS, false, false) == u"-" &&
                    translate_vk_to_text_utf16(VK_OEM_MINUS, true, false) == u"_",
                "OEM minus/underscore translation must match.");
        require(translate_vk_to_text_utf16(VK_OEM_5, false, false) == u"\\",
                "OEM backslash translation must yield '\\'.");
        require(translate_vk_to_text_utf16(VK_OEM_1, true, false) == u":",
                "Shift + OEM semicolon translation must yield ':'.");
    }

    class MockSccTarget final : public ISccCommandTarget
    {
    public:
        std::string last_call;
        std::string last_arg1;
        std::string last_arg2;
        double last_double{0.0};
        int last_int{0};
        bool last_bool{false};

        SccResult ok(const char* name)
        {
            last_call = name;
            return {true, true, {std::string{"OK:"} + name}};
        }

        SccResult scc_status() override { return ok("status"); }
        SccResult scc_set_panel_open(bool open) override { last_bool = open; return ok(open ? "open" : "close"); }
        SccResult scc_set_hotkey(std::string_view w, std::string_view c) override { last_arg1 = w; last_arg2 = c; return ok("hotkey"); }
        SccResult scc_preflight(bool ack) override { last_bool = ack; return ok("preflight"); }
        SccResult scc_rec_start(std::string_view m, std::string_view l) override { last_arg1 = m; last_arg2 = l; return ok("rec"); }
        SccResult scc_rec_stop() override { return ok("stop"); }
        SccResult scc_rec_toggle_pause() override { return ok("pause"); }
        SccResult scc_storage(std::string_view sub, double gb) override { last_arg1 = sub; last_double = gb; return ok("storage"); }
        SccResult scc_list_takes() override { return ok("takes"); }
        SccResult scc_list_profiles() override { return ok("profiles"); }
        SccResult scc_select_profile(std::string_view n) override { last_arg1 = n; return ok("profile"); }
        SccResult scc_select_rig(std::string_view id) override { last_arg1 = id; return ok("rig"); }
        SccResult scc_set_fov(double deg) override { last_double = deg; return ok("fov"); }
        SccResult scc_nle_play(double r) override { last_double = r; return ok("play"); }
        SccResult scc_nle_pause() override { return ok("pauseedit"); }
        SccResult scc_nle_seek(double s) override { last_double = s; return ok("seek"); }
        SccResult scc_nle_step(int f) override { last_int = f; return ok("step"); }
        SccResult scc_nle_mark(std::string_view a) override { last_arg1 = a; return ok("mark"); }
        SccResult scc_nle_add_cut() override { return ok("cut"); }
        SccResult scc_nle_undo() override { return ok("undo"); }
        SccResult scc_nle_redo() override { return ok("redo"); }
        SccResult scc_export_cfg(std::string_view k, std::string_view v) override { last_arg1 = k; last_arg2 = v; return ok("exportcfg"); }
        SccResult scc_export_trigger() override { return ok("export"); }
        SccResult scc_trace(std::string_view m) override { last_arg1 = m; return ok("trace"); }
        SccResult scc_reload() override { return ok("reload"); }
        SccResult scc_keys(std::string_view s, std::string_view a) override { last_arg1 = s; last_arg2 = a; return ok("keys"); }
    };

    void storage_budget_and_scc_console(const std::filesystem::path& directory)
    {
        // Storage budget evaluation tests.
        const auto s_ok = evaluate_storage_budget(1ULL * 1024ULL * 1024ULL * 1024ULL, 2, 10.0, 50ULL * 1024ULL * 1024ULL * 1024ULL, 2.0, true);
        require(s_ok.health == StorageHealth::ok, "Expected StorageHealth::ok with ample space.");
        require(std::string{storage_health_label(s_ok.health)} == "OK", "Expected OK label.");

        const auto s_low = evaluate_storage_budget(9500ULL * 1024ULL * 1024ULL, 4, 10.0, 50ULL * 1024ULL * 1024ULL * 1024ULL, 2.0, true);
        require(s_low.health == StorageHealth::low, "Expected StorageHealth::low near cap.");

        const auto s_full_cap = evaluate_storage_budget(10ULL * 1024ULL * 1024ULL * 1024ULL, 5, 10.0, 50ULL * 1024ULL * 1024ULL * 1024ULL, 2.0, true);
        require(s_full_cap.health == StorageHealth::full && s_full_cap.remaining_budget_bytes == 0,
                "Expected StorageHealth::full when cap is exhausted.");

        const auto s_full_disk = evaluate_storage_budget(0, 0, 10.0, 1500ULL * 1024ULL * 1024ULL, 2.0, true);
        require(s_full_disk.health == StorageHealth::full && s_full_disk.remaining_budget_bytes == 0,
                "Expected StorageHealth::full when free disk <= reserve.");
        require(format_bytes_human(1536) == "1.5 KiB", "format_bytes_human must format KiB cleanly.");

        // Live disk folder scan test.
        const auto takes_dir = directory / "takes";
        std::filesystem::create_directories(takes_dir);
        {
            std::ofstream m1(takes_dir / "take-0001.sctake.json", std::ios::binary);
            m1 << "{\"id\":\"take-0001\"}";
            std::ofstream r1(takes_dir / "take-0001.screplay", std::ios::binary);
            r1 << std::string(4096, 'A');
        }
        const auto live = query_live_storage_status(takes_dir, 10.0, 0.01);
        require(live.take_count == 1 && live.used_by_takes_bytes >= 4096,
                "query_live_storage_status must count manifests and artifact bytes.");

        // Path-safety helpers for brand-new (non-existent) export files and trailing slashes.
        const auto exp_dir = directory / "exports";
        std::filesystem::create_directories(exp_dir);
        const auto exp_dir_slash = std::filesystem::path{exp_dir.wstring() + L"\\"};
        const auto new_export = exp_dir / "DevTest01_ZoomRackFocus.mp4";
        const auto not_yet_created_dir = directory / "new_exports";
        const auto existing_export = exp_dir / "existing.mp4";
        {
            std::ofstream ef(existing_export, std::ios::binary);
            ef << "mp4";
        }
        require(!is_reparse_point(new_export),
                "is_reparse_point must return false for brand-new non-existent export file.");
        require(!is_reparse_point(not_yet_created_dir),
                "is_reparse_point must return false for not-yet-created local directory.");
        require(is_contained_path(exp_dir, new_export, false, false),
                "is_contained_path must accept non-existent export target inside Exports directory.");
        require(is_contained_path(exp_dir_slash, new_export, false, false),
                "is_contained_path must accept export target when base_dir has a trailing separator.");
        require(!is_contained_path(exp_dir, exp_dir / ".." / "escape.mp4", false, false),
                "is_contained_path must reject parent traversal outside Exports directory.");
        require(!is_contained_path(exp_dir, exp_dir, false, false),
                "is_contained_path must require candidate to be a strict child of base_dir.");
        require(is_contained_path(exp_dir, existing_export, true, false),
                "is_contained_path(require_regular_file=true) must accept existing regular file.");
        require(!is_contained_path(exp_dir, new_export, true, false),
                "is_contained_path(require_regular_file=true) must reject non-existent file.");
        require(is_safe_local_shell_path(not_yet_created_dir),
                "is_safe_local_shell_path must accept non-existent local export folder.");
        require(!is_safe_local_shell_path(std::filesystem::path{L"\\\\server\\share\\x"}),
                "is_safe_local_shell_path must reject UNC network paths.");

        // SCC console prefix detection and command dispatching.
        require(!is_scc_command_line("player.additem f 100"), "Vanilla command must not match scc prefix.");
        require(is_scc_command_line("  SCCHELP"), "Case-insensitive scchelp must match prefix.");
        require(is_scc_command_line("sccrec rolling"), "sccrec must match prefix.");

        MockSccTarget mock;
        require(!execute_scc_command("coc whiterunorigin", mock).recognized,
                "Non-scc command must return recognized=false.");

        const auto help_all = execute_scc_command("scchelp", mock);
        require(help_all.recognized && help_all.ok && help_all.lines.size() >= 28,
                "scchelp must list all 28 commands.");
        const auto help_nle = execute_scc_command("scchelp nle", mock);
        require(help_nle.recognized && help_nle.ok && !help_nle.lines.empty(),
                "scchelp nle must return NLE category help.");
        const auto help_bad = execute_scc_command("scchelp boguscat", mock);
        require(help_bad.recognized && !help_bad.ok, "Invalid scchelp category must report error.");

        require(execute_scc_command("SCCSTATUS", mock).ok && mock.last_call == "status", "sccstatus failed.");
        require(execute_scc_command("sccopen", mock).ok && mock.last_bool, "sccopen failed.");
        require(execute_scc_command("sccclose", mock).ok && !mock.last_bool, "sccclose failed.");
        require(execute_scc_command("scchotkey recstart Ctrl+Shift+R", mock).ok &&
                mock.last_arg1 == "recstart" && mock.last_arg2 == "Ctrl+Shift+R", "scchotkey failed.");
        require(execute_scc_command("scckeys", mock).ok && mock.last_call == "keys" && mock.last_arg1 == "status", "scckeys status failed.");
        require(execute_scc_command("scckeys diag", mock).ok && mock.last_call == "keys" && mock.last_arg1 == "diag", "scckeys diag failed.");
        require(execute_scc_command("scckeys reset", mock).ok && mock.last_call == "keys" && mock.last_arg1 == "reset", "scckeys reset failed.");
        require(execute_scc_command("sccreset", mock).ok && mock.last_call == "keys" && mock.last_arg1 == "reset", "sccreset failed.");
        require(execute_scc_command("scckeys check Shift+S", mock).ok &&
                mock.last_arg1 == "check" && mock.last_arg2 == "Shift+S", "scckeys check failed.");
        require(execute_scc_command("scckeys preset numpad", mock).ok &&
                mock.last_arg1 == "preset" && mock.last_arg2 == "numpad", "scckeys preset failed.");
        require(execute_scc_command("sccpreflight ack", mock).ok && mock.last_bool, "sccpreflight failed.");
        require(execute_scc_command("sccrec rolling Whiterun Gate", mock).ok &&
                mock.last_arg1 == "rolling" && mock.last_arg2 == "Whiterun Gate", "sccrec failed.");
        require(execute_scc_command("sccstop", mock).ok && mock.last_call == "stop", "sccstop failed.");
        require(execute_scc_command("sccpause", mock).ok && mock.last_call == "pause", "sccpause failed.");
        require(execute_scc_command("sccstorage cap 12.5", mock).ok &&
                mock.last_arg1 == "cap" && std::abs(mock.last_double - 12.5) < 0.001, "sccstorage failed.");
        require(execute_scc_command("sccstorage status", mock).ok &&
                mock.last_arg1 == "status", "sccstorage status failed.");
        require(execute_scc_command("scctakes", mock).ok && mock.last_call == "takes", "scctakes failed.");
        require(execute_scc_command("sccprofiles", mock).ok && mock.last_call == "profiles", "sccprofiles failed.");
        require(execute_scc_command("sccprofile \"Dialogue coverage\"", mock).ok &&
                mock.last_arg1 == "Dialogue coverage", "sccprofile failed.");
        require(execute_scc_command("sccrig 2", mock).ok && mock.last_arg1 == "2", "sccrig failed.");
        require(execute_scc_command("sccfov 55", mock).ok && std::abs(mock.last_double - 55.0) < 0.001, "sccfov failed.");
        require(execute_scc_command("sccplay 2", mock).ok && std::abs(mock.last_double - 2.0) < 0.001, "sccplay failed.");
        require(execute_scc_command("sccpauseedit", mock).ok && mock.last_call == "pauseedit", "sccpauseedit failed.");
        require(execute_scc_command("sccseek 4.5", mock).ok && std::abs(mock.last_double - 4.5) < 0.001, "sccseek failed.");
        require(execute_scc_command("sccstep -10", mock).ok && mock.last_int == -10, "sccstep failed.");
        require(execute_scc_command("sccmark in", mock).ok && mock.last_arg1 == "in", "sccmark failed.");
        require(execute_scc_command("scccut", mock).ok && mock.last_call == "cut", "scccut failed.");
        require(execute_scc_command("sccundo", mock).ok && mock.last_call == "undo", "sccundo failed.");
        require(execute_scc_command("sccredo", mock).ok && mock.last_call == "redo", "sccredo failed.");
        require(execute_scc_command("sccexportcfg fps 60", mock).ok &&
                mock.last_arg1 == "fps" && mock.last_arg2 == "60", "sccexportcfg failed.");
        require(execute_scc_command("sccexport", mock).ok && mock.last_call == "export", "sccexport failed.");
        require(execute_scc_command("scctrace on", mock).ok && mock.last_arg1 == "on", "scctrace failed.");
        require(execute_scc_command("sccreload", mock).ok && mock.last_call == "reload", "sccreload failed.");

        const auto bad_num = execute_scc_command("sccfov notanumber", mock);
        require(bad_num.recognized && !bad_num.ok, "Invalid numeric arg must return recognized=true, ok=false.");
        const auto unknown_scc = execute_scc_command("sccnonexistent", mock);
        require(unknown_scc.recognized && !unknown_scc.ok,
                "Unknown scc verb must still be intercepted with a helpful hint.");
    }

    void advanced_nle_and_key_conflicts(const std::filesystem::path& directory)
    {
        // Upgraded EditSequence: split, duplicate, insert_at, speed, transitions, project save/load.
        EditSequence seq;
        EditClip c1{"cut-1", "take-0001", 20s, 0s, 10s, "wide", "Intro", 1.0, 1.0F, 1.0F, false,
                    {TransitionType::fade_black, 1s}, {TransitionType::none, 0s}};
        EditClip c2{"cut-2", "take-0002", 20s, 2s, 12s, "close", "Reply", 2.0, 0.9F, 0.5F, false,
                    {TransitionType::cross_dissolve, 1s}, {TransitionType::dip_black, 1s}};
        seq.append(c1);
        seq.insert_at(1, c2);
        require(seq.duration() == 15s, "Speed 2.0x on 10s clip must yield 5s timeline duration (10+5=15s).");

        // Sample during Cross Dissolve at start of cut-2 (t=10.5s -> progress 0.5, blend partner = take-0001).
        const auto fx_samp = seq.sample(10s + 500ms);
        require(fx_samp.has_value() &&
                fx_samp->active_transition == TransitionType::cross_dissolve &&
                std::abs(fx_samp->transition_progress - 0.5F) < 0.02F &&
                fx_samp->blend_partner_take_id == "take-0001",
                "Cross dissolve must blend against previous clip at mid-transition.");

        // Split cut-1 at 4s into cut-1 (4s) + cut-1b (6s).
        seq.split("cut-1", 4s, "cut-1b");
        require(seq.clips().size() == 3 &&
                clip_timeline_duration(seq.clips()[0]) == 4s &&
                clip_timeline_duration(seq.clips()[1]) == 6s &&
                seq.duration() == 15s,
                "Split must preserve total duration and clear interior cut transitions.");

        // Duplicate cut-1 at index 1.
        seq.duplicate("cut-1", "cut-1-copy");
        require(seq.clips().size() == 4 && seq.clips()[1].id == "cut-1-copy",
                "Duplicate must insert clone adjacent to original.");

        // Save/load portable JSON project.
        const auto proj_path = directory / "test_project.scproj.json";
        save_sequence_project(seq, proj_path);
        const EditSequence loaded = load_sequence_project(proj_path);
        require(loaded.clips().size() == seq.clips().size() &&
                loaded.duration() == seq.duration() &&
                loaded.clips()[3].transition_in.type == TransitionType::cross_dissolve &&
                loaded.clips()[3].speed == 2.0,
                "Loaded sequence project must preserve cuts, speeds, and transitions.");

        // Assigned-key conflict resolution engine tests.
        const auto map = default_skyrim_control_map();
        require(dinput_scancode_to_vk(0x13) == 'R' && dinput_scancode_to_vk(0x40) == VK_F6 &&
                dinput_scancode_to_vk(0x47) == VK_NUMPAD7,
                "DirectInput DIK->VK translation failed.");

        DirectorSettings safe_settings;
        require(analyze_hotkey_conflict(HotkeySlot::toggle, safe_settings.toggle_hotkey, safe_settings, map).worst == ConflictSeverity::clean,
                "Default Shift+F8 toggle must be CLEAN.");
        require(analyze_hotkey_conflict(HotkeySlot::rec_start, safe_settings.rec_start_hotkey, safe_settings, map).worst == ConflictSeverity::clean,
                "Default Shift+F6 rec_start must be CLEAN.");
        require(analyze_hotkey_conflict(HotkeySlot::rec_pause, safe_settings.rec_pause_hotkey, safe_settings, map).worst == ConflictSeverity::clean,
                "Default Shift+F7 rec_pause must be CLEAN.");
        require(analyze_hotkey_conflict(HotkeySlot::rec_stop, safe_settings.rec_stop_hotkey, safe_settings, map).worst == ConflictSeverity::clean,
                "Default Shift+F10 rec_stop must be CLEAN.");

        // Shift+S / Shift+R / Shift+P must flag HIGH gameplay collision against Skyrim ControlMap.
        require(analyze_hotkey_conflict(HotkeySlot::rec_stop, parse_hotkey("Shift+S"), safe_settings, map).worst == ConflictSeverity::high,
                "Shift+S must report HIGH conflict (Shift=Run + S=Back).");
        require(analyze_hotkey_conflict(HotkeySlot::rec_start, parse_hotkey("Shift+R"), safe_settings, map).worst == ConflictSeverity::high,
                "Shift+R must report HIGH conflict (Shift=Run + R=Ready Weapon).");

        // Bare W / Esc / Duplicate must be FORBIDDEN.
        require(analyze_hotkey_conflict(HotkeySlot::rec_start, parse_hotkey("W"), safe_settings, map).worst == ConflictSeverity::forbidden,
                "Bare W must be FORBIDDEN.");
        const auto dup_rep = analyze_hotkey_conflict(HotkeySlot::rec_stop, safe_settings.toggle_hotkey, safe_settings, map);
        require(dup_rep.worst == ConflictSeverity::forbidden && dup_rep.has_internal_duplicate &&
                dup_rep.duplicate_slot == HotkeySlot::toggle,
                "Duplicate Scope A chord must report internal duplicate.");

        // Numpad preset & suggest_clean_hotkey must produce CLEAN bindings.
        apply_hotkey_preset(safe_settings, HotkeyPreset::numpad);
        require(analyze_hotkey_conflict(HotkeySlot::rec_start, safe_settings.rec_start_hotkey, safe_settings, map).worst == ConflictSeverity::clean &&
                suggest_clean_hotkey(HotkeySlot::rec_start, safe_settings, map).enabled,
                "Numpad preset and clean hotkey suggestion must be CLEAN.");
    }

    void media_foundation_nle_roundtrip(const std::filesystem::path& directory)
    {
        const auto media_dir = directory / "media";
        std::filesystem::create_directories(media_dir);
        const auto take_a = media_dir / "take-a.mp4";
        const auto take_b = media_dir / "take-b.mp4";

        auto encode_solid_mp4 = [&](const std::filesystem::path& out_path, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
            VideoRecorder rec;
            VideoRecorderConfig cfg{320, 180, 30, 2'000'000U};
            std::string err;
            require(rec.start(out_path, cfg, &err), err.c_str());

            std::vector<std::uint8_t> rgba(320ULL * 180ULL * 4ULL);
            for (int f = 0; f < 15; ++f) {
                for (std::size_t i = 0; i < rgba.size(); i += 4ULL) {
                    rgba[i + 0] = static_cast<std::uint8_t>(std::min<int>(255, r + f * 3));
                    rgba[i + 1] = g;
                    rgba[i + 2] = b;
                    rgba[i + 3] = 255;
                }
                require(rec.push_cpu_frame(rgba.data(), 320, 180, 320 * 4, false, static_cast<std::int64_t>(f) * 33'333LL),
                        "push_cpu_frame must queue synthetic frames.");
            }
            std::uint64_t bytes = 0;
            require(rec.stop(&bytes, &err) && bytes > 1024, "VideoRecorder must finalize non-empty MP4.");
        };

        encode_solid_mp4(take_a, 200, 40, 35);
        encode_solid_mp4(take_b, 35, 190, 90);

        const Mp4Metadata meta_a = probe_mp4_metadata(take_a);
        require(meta_a.valid && meta_a.width == 320 && meta_a.height == 180 && meta_a.duration_seconds > 0.3,
                "probe_mp4_metadata must read encoded MP4 dimensions and duration.");

        RgbaFrame dec_a;
        std::string dec_err;
        require(decode_mp4_frame_at(take_a, 200ms, 320, 180, dec_a, &dec_err) && dec_a.valid(),
                "decode_mp4_frame_at must decode scrubbed RGBA frame.");
        require(dec_a.pixels[0] > 140 && dec_a.pixels[2] < 90,
                "Decoded frame from red take-a must preserve red dominance over blue.");

        // Export 2-clip sequence with Cross Dissolve to both MP4 and PNG sequence.
        EditSequence seq;
        seq.append(EditClip{"cut-a", "take-a", 500ms, 0s, 400ms, "wide", "A", 1.0, 1.0F, 1.0F, false, {}, {}});
        seq.append(EditClip{"cut-b", "take-b", 500ms, 0s, 400ms, "close", "B", 1.0, 1.0F, 1.0F, false,
                            {TransitionType::cross_dissolve, 200ms}, {}});

        std::unordered_map<std::string, std::filesystem::path> mp4_map = {
            {"take-a", take_a},
            {"take-b", take_b},
        };

        {
            VideoExporter exporter;
            ExportConfig ecfg;
            ecfg.format = ExportFormat::mp4_h264_mf;
            ecfg.preset = QualityPreset::balanced;
            ecfg.width = 320;
            ecfg.height = 180;
            ecfg.fps = 30;
            const auto out_mp4 = media_dir / "exported.mp4";
            require(exporter.start_export(seq, mp4_map, ecfg, out_mp4), "MP4 export must start.");
            for (int wait = 0; wait < 200 && exporter.progress().running; ++wait) {
                std::this_thread::sleep_for(20ms);
            }
            const auto prog = exporter.progress();
            require(prog.finished && prog.succeeded, "MP4 sequence export must finish cleanly.");
            const auto out_meta = probe_mp4_metadata(out_mp4);
            require(out_meta.valid && out_meta.duration_seconds > 0.5, "Exported MP4 must be valid playable video.");
        }

        {
            VideoExporter exporter;
            ExportConfig ecfg;
            ecfg.format = ExportFormat::png_sequence;
            ecfg.width = 320;
            ecfg.height = 180;
            ecfg.fps = 24;
            const auto png_dir = media_dir / "png_seq";
            require(exporter.start_export(seq, mp4_map, ecfg, png_dir), "PNG export must start.");
            for (int wait = 0; wait < 200 && exporter.progress().running; ++wait) {
                std::this_thread::sleep_for(20ms);
            }
            const auto prog = exporter.progress();
            require(prog.finished && prog.succeeded, "PNG sequence export must succeed.");
            const auto f1 = png_dir / "frame_000001.png";
            require(std::filesystem::exists(f1) && std::filesystem::file_size(f1) > 100,
                    "Exported PNG sequence must contain valid image frames.");
            std::ifstream pin(f1, std::ios::binary);
            char magic[4]{};
            pin.read(magic, 4);
            require(static_cast<unsigned char>(magic[0]) == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G',
                    "Exported PNG frame must carry PNG magic signature.");
        }

        // Verify VideoPlayer::invalidate_file synchronously drops IMFSourceReader handle for immediate delete.
        {
            const auto temp_del = media_dir / "temp-del.mp4";
            encode_solid_mp4(temp_del, 90, 120, 210);
            VideoPlayer player;
            PreviewFrameRequest req;
            req.primary_mp4 = temp_del;
            req.primary_time = 150ms;
            player.request_frame(req);
            for (int w = 0; w < 100 && player.status_text().find("320x") == std::string::npos; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            const std::string st_msg =
                "VideoPlayer worker must open and decode temp_del before invalidation (status='" +
                player.status_text() + "').";
            require(player.status_text().find("320x") != std::string::npos, st_msg.c_str());
            player.invalidate_file(temp_del);
            std::error_code del_ec;
            const bool removed = std::filesystem::remove(temp_del, del_ec);
            require(removed && !del_ec && !std::filesystem::exists(temp_del, del_ec),
                    "VideoPlayer::invalidate_file must release file locks synchronously for deletion.");
        }
    }

    void audio_aac_and_export_protection_roundtrip(const std::filesystem::path& directory)
    {
        const auto audio_dir = directory / "audio_media";
        std::filesystem::create_directories(audio_dir);

        // 1. Verify non-clobbering export auto-numbering vs explicit overwrite.
        const auto base_out = audio_dir / "dup.mp4";
        {
            std::ofstream f(base_out, std::ios::binary);
            f << "x";
        }
        {
            std::ofstream f(audio_dir / "dup (1).mp4", std::ios::binary);
            f << "y";
        }
        require(resolve_unique_export_path(base_out, false).filename() == "dup (2).mp4",
                "resolve_unique_export_path must increment to (2) when base and (1) exist.");
        require(resolve_unique_export_path(base_out, true) == base_out,
                "resolve_unique_export_path must preserve original path when overwrite_existing=true.");

        // 2. Encode two H.264+AAC MP4 takes with synthesized 440Hz & 660Hz stereo PCM.
        auto encode_av_take = [&](const std::filesystem::path& out_path, double freq_hz, std::uint8_t r, std::uint8_t b) {
            VideoRecorder rec;
            VideoRecorderConfig cfg;
            cfg.target_width = 320;
            cfg.target_height = 180;
            cfg.fps = 30;
            cfg.bitrate_bps = 2'000'000U;
            cfg.enable_audio = true;
            std::string err;
            require(rec.start(out_path, cfg, &err), err.c_str());
            require(rec.stats().audio_enabled, "VideoRecorder must initialize AAC stream when enable_audio=true.");

            std::vector<std::uint8_t> rgba(320ULL * 180ULL * 4ULL);
            std::vector<std::int16_t> pcm(1600ULL * 2ULL); // 1 video frame @ 30fps = 1600 samples @ 48kHz
            constexpr double kTwoPi = 6.283185307179586;
            for (int f = 0; f < 15; ++f) {
                for (std::size_t i = 0; i < rgba.size(); i += 4ULL) {
                    rgba[i + 0] = r;
                    rgba[i + 1] = 80;
                    rgba[i + 2] = b;
                    rgba[i + 3] = 255;
                }
                require(rec.push_cpu_frame(rgba.data(), 320, 180, 320 * 4, false, static_cast<std::int64_t>(f) * 33'333LL),
                        "push_cpu_frame must succeed for A/V take.");

                const std::size_t base_sample = static_cast<std::size_t>(f) * 1600ULL;
                for (std::size_t s = 0; s < 1600ULL; ++s) {
                    const double t = static_cast<double>(base_sample + s) / 48000.0;
                    const auto sample = static_cast<std::int16_t>(std::lround(16000.0 * std::sin(kTwoPi * freq_hz * t)));
                    pcm[s * 2ULL] = sample;
                    pcm[s * 2ULL + 1ULL] = sample;
                }
                require(rec.push_audio_pcm(pcm.data(), 1600ULL, false),
                        "push_audio_pcm must queue 48kHz stereo PCM samples.");
            }
            std::uint64_t bytes = 0;
            require(rec.stop(&bytes, &err) && bytes > 1024, "VideoRecorder must finalize A/V MP4 cleanly.");
        };

        const auto take_a = audio_dir / "tone-a.mp4";
        const auto take_b = audio_dir / "tone-b.mp4";
        encode_av_take(take_a, 440.0, 210, 40);
        encode_av_take(take_b, 660.0, 40, 210);

        const Mp4Metadata meta_a = probe_mp4_metadata(take_a);
        require(meta_a.valid && meta_a.has_audio, "Encoded A/V MP4 must report has_audio=true.");

        const auto peaks_a = extract_mp4_waveform_peaks(take_a, 64ULL);
        require(peaks_a.size() == 64ULL, "extract_mp4_waveform_peaks must return requested bucket count.");
        float max_peak_a = 0.0F;
        for (const float p : peaks_a) {
            max_peak_a = std::max(max_peak_a, p);
        }
        require(max_peak_a > 0.15F, "Waveform peaks from 440Hz tone must exceed 0.15.");

        // 3. Export 2-clip Cross Dissolve sequence with audio ON and verify AAC output.
        EditSequence seq;
        seq.append(EditClip{"c-a", "tone-a", 500ms, 0s, 400ms, "wide", "ToneA", 1.0, 1.0F, 1.0F, false, {}, {}});
        seq.append(EditClip{"c-b", "tone-b", 500ms, 0s, 400ms, "close", "ToneB", 1.0, 1.0F, 0.85F, false,
                            {TransitionType::cross_dissolve, 200ms}, {}});
        std::unordered_map<std::string, std::filesystem::path> av_map = {
            {"tone-a", take_a},
            {"tone-b", take_b},
        };

        {
            VideoExporter exporter;
            ExportConfig ecfg;
            ecfg.format = ExportFormat::mp4_h264_mf;
            ecfg.width = 320;
            ecfg.height = 180;
            ecfg.fps = 30;
            ecfg.include_game_audio = true;
            const auto out_av = audio_dir / "mixed_av.mp4";
            require(exporter.start_export(seq, av_map, ecfg, out_av), "Audio-mixed MP4 export must start.");
            for (int w = 0; w < 250 && exporter.progress().running; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            const auto prog = exporter.progress();
            require(prog.finished && prog.succeeded, "Audio-mixed MP4 export must succeed.");
            const auto out_meta = probe_mp4_metadata(out_av);
            require(out_meta.valid && out_meta.has_audio, "Mixed export MP4 must preserve AAC audio stream.");
            const auto out_peaks = extract_mp4_waveform_peaks(out_av, 32ULL);
            float out_max = 0.0F;
            for (const float p : out_peaks) {
                out_max = std::max(out_max, p);
            }
            require(out_max > 0.15F, "Mixed export MP4 waveform peaks must show non-silent mixed audio.");
        }

        // 4. Verify include_game_audio=false omits audio stream cleanly.
        {
            VideoExporter exporter;
            ExportConfig ecfg;
            ecfg.format = ExportFormat::mp4_h264_mf;
            ecfg.width = 320;
            ecfg.height = 180;
            ecfg.fps = 30;
            ecfg.include_game_audio = false;
            const auto out_silent = audio_dir / "video_only.mp4";
            require(exporter.start_export(seq, av_map, ecfg, out_silent), "Silent MP4 export must start.");
            for (int w = 0; w < 250 && exporter.progress().running; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            const auto prog = exporter.progress();
            require(prog.finished && prog.succeeded, "Silent MP4 export must succeed.");
            const auto out_meta = probe_mp4_metadata(out_silent);
            require(out_meta.valid && !out_meta.has_audio,
                    "Export with include_game_audio=false must produce a video-only MP4.");
        }
    }

    void track_b_live_audio_playback_tests(const std::filesystem::path& directory)
    {
        // Deterministic PCM buffers: 48 kHz stereo for 2.0 seconds (96,000 frames).
        constexpr std::size_t kFrames2s = 48000U * 2U;
        std::vector<std::int16_t> pcm_a(kFrames2s * 2U, 10000);
        std::vector<std::int16_t> pcm_b(kFrames2s * 2U, 20000);
        // Ramp take for speed check: amplitude = frame index mod 10000.
        std::vector<std::int16_t> pcm_ramp(kFrames2s * 2U, 0);
        for (std::size_t f = 0; f < kFrames2s; ++f) {
            const auto v = static_cast<std::int16_t>(f % 10000U);
            pcm_ramp[f * 2U] = v;
            pcm_ramp[f * 2U + 1U] = v;
        }

        auto lookup = [&](const std::string& id) -> const std::vector<std::int16_t>* {
            if (id == "take-a") {
                return &pcm_a;
            }
            if (id == "take-b") {
                return &pcm_b;
            }
            if (id == "take-ramp") {
                return &pcm_ramp;
            }
            return nullptr;
        };

        // 1. Cross-dissolve, fade_black, dip_black, mute, and master clamp checks.
        EditSequence seq;
        seq.append(EditClip{"c1", "take-a", 2s, 0s, 1s, "wide", "A", 1.0, 1.0F, 1.0F, false,
                            {TransitionType::fade_black, 200ms}, {}});
        seq.append(EditClip{"c2", "take-b", 2s, 0s, 1s, "close", "B", 1.0, 1.0F, 1.0F, false,
                            {TransitionType::cross_dissolve, 200ms},
                            {TransitionType::dip_black, 200ms}});

        std::vector<std::int16_t> out;

        // Master mute must zero output cleanly.
        mix_timeline_pcm_window(seq, 500ms, 480U, lookup, 1.0F, true, out);
        require(out.size() == 960U && out[0] == 0 && out[959] == 0,
                "Master mute must produce exact silence.");

        // Fade black start at t=0 -> near 0, midpoint t=100ms -> ~5000.
        mix_timeline_pcm_window(seq, 0s, 8U, lookup, 1.0F, false, out);
        require(std::abs(out[0]) < 100, "fade_black start at t=0 must attenuate near zero.");
        mix_timeline_pcm_window(seq, 100ms, 8U, lookup, 1.0F, false, out);
        require(std::abs(out[0] - 5000) < 250, "fade_black midpoint must sit near 50% gain.");

        // Cross-dissolve midpoint at t=1100ms (100ms into 200ms dissolve): 0.5*10000 + 0.5*20000 = 15000.
        mix_timeline_pcm_window(seq, 1100ms, 8U, lookup, 1.0F, false, out);
        require(std::abs(out[0] - 15000) < 300,
                "cross_dissolve midpoint must blend outgoing take-a and incoming take-b cleanly.");

        // Dip-to-black midpoint at t=1900ms (100ms into final 200ms dip_black): ~0 amplitude.
        mix_timeline_pcm_window(seq, 1900ms, 8U, lookup, 1.0F, false, out);
        require(std::abs(out[0]) < 250, "dip_black midpoint must dip audio near silence.");

        // Clamp check with 2.0x master volume on +20000 PCM -> clamped to 32767.
        mix_timeline_pcm_window(seq, 1400ms, 8U, lookup, 2.0F, false, out);
        require(out[0] == 32767 && out[1] == 32767,
                "Master boost beyond int16 max must saturate cleanly at 32767.");

        // Wipe transitions preserve full unity audio gain (matching VideoExporter audio mix).
        EditSequence wipe_seq;
        wipe_seq.append(EditClip{"w1", "take-a", 2s, 0s, 1s, "wide", "W", 1.0, 1.0F, 1.0F, false,
                                 {TransitionType::wipe_left, 200ms},
                                 {TransitionType::wipe_right, 200ms}});
        mix_timeline_pcm_window(wipe_seq, 50ms, 8U, lookup, 1.0F, false, out);
        require(std::abs(out[0] - 10000) < 100,
                "wipe_left audio must keep 1.0x unity gain rather than dipping.");
        mix_timeline_pcm_window(wipe_seq, 950ms, 8U, lookup, 1.0F, false, out);
        require(std::abs(out[0] - 10000) < 100,
                "wipe_right audio must keep 1.0x unity gain rather than fading out.");

        // 2. Speed 2.0x source_time progression + clip mute.
        EditSequence ramp_seq;
        ramp_seq.append(EditClip{"r1", "take-ramp", 2s, 0s, 1s, "wide", "Ramp", 2.0, 1.0F, 1.0F, false, {}, {}});
        mix_timeline_pcm_window(ramp_seq, 100ms, 4U, lookup, 1.0F, false, out);
        // At 100ms timeline with speed 2.0x -> source_time 200ms = frame 9600 mod 10000 = 9600.
        require(std::abs(out[0] - 9600) < 100,
                "Clip speed 2.0x must sample PCM at 2x source offset.");

        EditSequence muted_seq;
        muted_seq.append(EditClip{"r1", "take-ramp", 2s, 0s, 1s, "wide", "Ramp", 2.0, 1.0F, 1.0F, true, {}, {}});
        mix_timeline_pcm_window(muted_seq, 100ms, 4U, lookup, 1.0F, false, out);
        require(out[0] == 0 && out[1] == 0, "Clip mute must silence that clip cleanly.");

        // 3. AudioPlaybackEngine lifecycle, file invalidation, and clean shutdown.
        const auto dummy_mp4 = directory / "track_b_dummy_take.mp4";
        {
            std::ofstream f(dummy_mp4, std::ios::binary);
            f << "not_a_real_mp4";
        }
        AudioPlaybackEngine engine;
        engine.set_takes({{"take-a", dummy_mp4}});
        engine.set_sequence(seq);
        engine.update_playback_state(true, true, "", 0s, 1.0F, false);
        std::this_thread::sleep_for(25ms);
        engine.invalidate_file(dummy_mp4);
        engine.stop();
        engine.shutdown();
        require(!engine.is_playing(), "AudioPlaybackEngine must not report playing after stop/shutdown.");
        const auto idle_peaks = engine.current_peak_levels();
        require(idle_peaks.left == 0.0F && idle_peaks.right == 0.0F,
                "AudioPlaybackEngine peak meter must reset to 0 after stop/shutdown.");

        const auto empty_peaks = compute_stereo_peak_levels({});
        require(empty_peaks.left == 0.0F && empty_peaks.right == 0.0F,
                "Empty PCM buffer must yield zero stereo peaks.");

        const std::vector<std::int16_t> test_pcm = {-32768, 16384, 0, -8192};
        const auto test_peaks = compute_stereo_peak_levels(test_pcm);
        require(test_peaks.left >= 0.999F && test_peaks.right >= 0.49F && test_peaks.right <= 0.51F,
                "compute_stereo_peak_levels must measure INT16_MIN and half-scale right peaks accurately.");

        bool found_cut_continue = false;
        bool found_ctrl_zoom = false;
        for (const auto& sc : panel_nle_shortcuts()) {
            if (sc.action != nullptr && std::string(sc.action).find("Cut & Continue") != std::string::npos) {
                found_cut_continue = true;
            }
            if (sc.keys != nullptr && std::string(sc.keys).find("Ctrl+=/-") != std::string::npos) {
                found_ctrl_zoom = true;
            }
        }
        require(found_cut_continue && found_ctrl_zoom,
                "Scope B panel_nle_shortcuts must reflect Cut & Continue and Ctrl+=/- zoom labels.");
    }

    void track_c_screplay_v2_and_multicam_tests(const std::filesystem::path& directory)
    {
        // 1. Binary .screplay v2 write/probe/read & legacy detection.
        const auto replay_v2_path = directory / "take-0007.screplay";
        const auto legacy_path = directory / "legacy-take.screplay";
        {
            std::ofstream lf(legacy_path, std::ios::binary);
            lf << "SCREPLAY1|take-0001|Dialogue|timed\n";
        }
        ReplayFileHeader legacy_hdr;
        ReplayBuffer legacy_buf;
        require(probe_screplay_header(legacy_path, legacy_hdr) == ReplayReadStatus::legacy_header_only,
                "Legacy SCREPLAY1 file must be detected cleanly.");
        require(read_screplay_v2(legacy_path, legacy_hdr, legacy_buf) == ReplayReadStatus::legacy_header_only,
                "read_screplay_v2 must return legacy_header_only for SCREPLAY1 files.");

        ReplayFileHeader hdr;
        hdr.take_id = "take-0007";
        hdr.profile_id = "dialogue";
        hdr.primary_camera_id = "wide";
        hdr.scene_origin = Vector3{100.0F, 200.0F, 30.0F};
        hdr.actors = {{1ULL, "Prisoner"}, {0x14ULL, "Lydia"}};

        std::vector<SceneFrame> frames(3);
        for (int i = 0; i < 3; ++i) {
            frames[static_cast<std::size_t>(i)].timestamp = Timestamp{i * 40'000LL};
            frames[static_cast<std::size_t>(i)].actor_count = 2U;
            frames[static_cast<std::size_t>(i)].actors[0] = ActorState{
                1ULL, 0x3CULL, Vector3{100.0F + i * 20.0F, 200.0F, 30.0F},
                euler_xyz_to_quaternion(0.0F, 0.0F, static_cast<float>(i) * 0.4F), false};
            frames[static_cast<std::size_t>(i)].actors[1] = ActorState{
                0x14ULL, 0x3CULL, Vector3{150.0F, 320.0F, 30.0F},
                euler_xyz_to_quaternion(0.0F, 0.0F, 3.14159F), (i == 2)};
        }

        std::string err;
        require(write_screplay_v2(replay_v2_path, hdr, frames, &err),
                "write_screplay_v2 must succeed atomically.");
        ReplayFileHeader read_hdr;
        ReplayBuffer loaded_buf;
        require(read_screplay_v2(replay_v2_path, read_hdr, loaded_buf, &err) == ReplayReadStatus::ok,
                "read_screplay_v2 must load written v2 replay cleanly.");
        require(read_hdr.take_id == "take-0007" && read_hdr.profile_id == "dialogue" &&
                read_hdr.primary_camera_id == "wide" && read_hdr.actors.size() == 2U &&
                read_hdr.actors[1].name == "Lydia" && loaded_buf.frame_count() == 3U,
                "Loaded .screplay v2 metadata and frame count must roundtrip exactly.");

        const auto mid_samp = loaded_buf.sample(Timestamp{20'000LL});
        require(mid_samp.status == SampleStatus::available && mid_samp.frame.has_value() &&
                std::abs(mid_samp.frame->actors[0].position.x - 110.0F) < 0.2F,
                "ReplayBuffer sample at midpoint must interpolate actor positions.");

        // 2. ReplayCaptureSession lock-free SPSC capture -> worker drain -> file.
        const auto session_path = directory / "session-v2.screplay";
        ReplayCaptureSession session;
        session.start("take-0008", "dialogue", "wide");
        for (int i = 0; i < 3; ++i) {
            require(session.push_frame_from_game_thread(frames[static_cast<std::size_t>(i)], hdr.actors),
                    "ReplayCaptureSession SPSC queue push must succeed.");
        }
        std::this_thread::sleep_for(40ms);
        std::uint64_t written_frames = 0;
        require(session.stop_and_write(session_path, &written_frames, &err) && written_frames == 3ULL,
                "ReplayCaptureSession must flush and write 3 frames cleanly.");

        // 3. CameraRigSolver, CW yaw handedness, "midpoint" profile validation & security bounds.
        const Quaternion cw_q = skyrim_euler_to_quaternion(0.0F, 0.0F, 1.5707963F);
        const Quaternion ccw_neg_q = euler_xyz_to_quaternion(0.0F, 0.0F, -1.5707963F);
        require(std::abs(cw_q.w - ccw_neg_q.w) < 1e-4F && std::abs(cw_q.z - ccw_neg_q.z) < 1e-4F,
                "skyrim_euler_to_quaternion must negate Skyrim clockwise Z heading.");

        CameraRig wide_rig{"wide", "Wide two-shot", "midpoint", Vector3{0.0F, -320.0F, 155.0F}, {}, 70.0F, "follow"};
        CameraRig speaker_a_rig{"speaker-a", "Speaker A close-up", "actor_a", Vector3{45.0F, 145.0F, 128.0F}, {}, 40.0F, "follow"};
        CameraRig speaker_b_rig{"speaker-b", "Reply closeup", "actor_b", Vector3{0.0F, 120.0F, 108.0F}, {}, 45.0F, "orbit"};
        CameraRig shoulder_rig{"shoulder", "Over-shoulder", "actor_a", Vector3{55.0F, -95.0F, 138.0F}, {}, 55.0F, "follow"};
        {
            SceneFrame pitched_frame = frames[0];
            pitched_frame.actors[0].orientation = skyrim_euler_to_quaternion(1.2F, 0.4F, 0.0F);
            const SolvedCameraPose pitched_pose = solve_camera_rig_pose(
                wide_rig, &pitched_frame, hdr.scene_origin, 0.0);
            require(pitched_pose.position.z >= pitched_frame.actors[0].position.z + 24.0F,
                    "Actor camera pitch must never tilt a camera rig underground.");

            SceneFrame front_frame{};
            front_frame.actor_count = 2U;
            front_frame.actors[0] = ActorState{
                1ULL, 0x3CULL, Vector3{0.0F, 0.0F, 0.0F},
                skyrim_euler_to_quaternion(0.0F, 0.0F, 0.0F), false};
            front_frame.actors[1] = ActorState{
                0x14ULL, 0x3CULL, Vector3{0.0F, 220.0F, 0.0F},
                skyrim_euler_to_quaternion(0.0F, 0.0F, 3.14159F), false};
            const SolvedCameraPose pose_a = solve_camera_rig_pose(
                speaker_a_rig, &front_frame, Vector3{}, 0.0);
            require(pose_a.position.y > front_frame.actors[0].position.y + 80.0F,
                    "actor_a closeup rig must position camera in front (+Y) facing actor_a.");
            const SolvedCameraPose pose_sh = solve_camera_rig_pose(
                shoulder_rig, &front_frame, Vector3{}, 0.0);
            require(pose_sh.look_target.y > front_frame.actors[1].position.y - 10.0F,
                    "shoulder rig must aim across actor_a toward actor_b.");
        }
        {
            CameraProfile mp_prof = builtin_profiles().front();
            mp_prof.builtin = false;
            mp_prof.id = "custom-midpoint";
            mp_prof.rigs[0].anchor = "midpoint";
            validate_profile(mp_prof);
        }
        {
            const auto bad_replay = directory / "corrupt.screplay";
            {
                std::ofstream out(bad_replay, std::ios::binary | std::ios::trunc);
                out << "SCREPLAY2\x01\x02\x03\x04truncated_corrupt_header";
            }
            ReplayFileHeader bad_hdr;
            ReplayBuffer bad_buf;
            std::string bad_err;
            require(read_screplay_v2(bad_replay, bad_hdr, bad_buf, &bad_err) != ReplayReadStatus::ok,
                    "Corrupt .screplay file must be rejected cleanly.");

            const auto deep_proj = directory / "deep_nested.scproj.json";
            {
                std::ofstream out(deep_proj, std::ios::binary | std::ios::trunc);
                for (int d = 0; d < 24; ++d) {
                    out << "{\"a\":";
                }
                out << "1";
                for (int d = 0; d < 24; ++d) {
                    out << "}";
                }
            }
            rejects([&]() { (void)load_sequence_project(deep_proj); });
        }
        const SolvedCameraPose pose_b = solve_camera_rig_pose(
            speaker_b_rig, &frames[0], hdr.scene_origin, 1.5);
        require(pose_b.anchor_resolved && pose_b.fov_degrees == 45.0F &&
                pose_b.look_target.z > 130.0F,
                "solve_camera_rig_pose must resolve actor_b anchor and eye-level aim target.");

        const NormalizedCropRect same_crop = compute_virtual_camera_crop(wide_rig, wide_rig);
        require(same_crop.is_identity(), "Same rig must produce identity crop.");
        const NormalizedCropRect b_crop = compute_virtual_camera_crop(speaker_b_rig, wide_rig);
        require(!b_crop.is_identity() && b_crop.u0 >= 0.0F && b_crop.u1 <= 1.0F &&
                b_crop.u0 > 0.1F && (b_crop.u1 - b_crop.u0) < 0.90F,
                "actor_b closeup crop must pan right and tighten normalized bounds inside [0,1].");

        // 4. Multi-camera VideoExporter roundtrip (real B-cam MP4 + virtual crop + continuous audio).
        const auto mc_dir = directory / "multicam_rt";
        std::filesystem::create_directories(mc_dir);
        const auto master_mp4 = mc_dir / "take-mc.mp4";
        const auto bcam_mp4 = mc_dir / "take-mc__speaker-b.mp4";

        // Build split blue/green master video with 440Hz audio (500ms @ 30fps)
        {
            VideoRecorder rec;
            VideoRecorderConfig cfg;
            cfg.target_width = 320;
            cfg.target_height = 180;
            cfg.fps = 30;
            cfg.bitrate_bps = 1'500'000U;
            cfg.enable_audio = true;
            require(rec.start(master_mp4, cfg), "Master multicam test MP4 must start.");
            std::vector<std::uint8_t> bgra(320ULL * 180ULL * 4ULL, 255);
            for (int y = 0; y < 180; ++y) {
                for (int x = 0; x < 320; ++x) {
                    const std::size_t idx = (static_cast<std::size_t>(y) * 320ULL + static_cast<std::size_t>(x)) * 4ULL;
                    if (x < 160) {
                        bgra[idx + 0] = 200; // B
                        bgra[idx + 1] = 25;  // G
                        bgra[idx + 2] = 15;  // R
                    } else {
                        bgra[idx + 0] = 30;  // B
                        bgra[idx + 1] = 215; // G
                        bgra[idx + 2] = 25;  // R
                    }
                }
            }
            std::vector<std::int16_t> pcm(1600ULL * 2ULL, 0);
            for (std::size_t i = 0; i < 1600ULL; ++i) {
                const auto v = static_cast<std::int16_t>(
                    std::lround(12000.0 * std::sin(2.0 * 3.14159265 * 440.0 * static_cast<double>(i) / 48000.0)));
                pcm[i * 2ULL] = v;
                pcm[i * 2ULL + 1ULL] = v;
            }
            for (int f = 0; f < 15; ++f) {
                const std::int64_t pts = static_cast<std::int64_t>(f) * 33'333LL;
                require(rec.push_cpu_frame(bgra.data(), 320, 180, 320 * 4, true, pts), "Master frame push.");
                (void)rec.push_audio_pcm(pcm.data(), 1600ULL, false);
            }
            std::uint64_t b = 0;
            require(rec.stop(&b) && b > 0, "Master MP4 must finalize cleanly.");
        }

        // Build pure RED silent B-cam MP4 (500ms @ 30fps, video-only)
        {
            VideoRecorder rec;
            VideoRecorderConfig cfg;
            cfg.target_width = 320;
            cfg.target_height = 180;
            cfg.fps = 30;
            cfg.bitrate_bps = 1'500'000U;
            cfg.enable_audio = false;
            require(rec.start(bcam_mp4, cfg), "B-cam test MP4 must start.");
            std::vector<std::uint8_t> bgra(320ULL * 180ULL * 4ULL, 255);
            for (std::size_t p = 0; p < 320ULL * 180ULL; ++p) {
                bgra[p * 4ULL + 0] = 20;  // B
                bgra[p * 4ULL + 1] = 20;  // G
                bgra[p * 4ULL + 2] = 230; // R
            }
            for (int f = 0; f < 15; ++f) {
                require(rec.push_cpu_frame(bgra.data(), 320, 180, 320 * 4, true, static_cast<std::int64_t>(f) * 33'333LL),
                        "B-cam frame push.");
            }
            std::uint64_t b = 0;
            require(rec.stop(&b) && b > 0, "B-cam MP4 must finalize cleanly.");
        }

        // Case A: Real B-cam switch + master audio continuity
        {
            EditSequence mc_seq;
            mc_seq.append(EditClip{"mc1", "take-mc", 500ms, 0s, 300ms, "wide", "Wide", 1.0, 1.0F, 1.0F, false, {}, {}});
            mc_seq.append(EditClip{"mc2", "take-mc", 500ms, 0s, 300ms, "speaker-b", "B-Cam", 1.0, 1.0F, 1.0F, false, {}, {}});
            std::unordered_map<std::string, std::filesystem::path> tmap{{"take-mc", master_mp4}};
            std::unordered_map<std::string, ExportCameraSource> cmap{
                {"take-mc|wide", ExportCameraSource{master_mp4, 0.0F, 0.0F, 1.0F, 1.0F}},
                {"take-mc|speaker-b", ExportCameraSource{bcam_mp4, 0.0F, 0.0F, 1.0F, 1.0F}},
            };
            const auto out_real = mc_dir / "exported_real_multicam.mp4";
            VideoExporter exporter;
            ExportConfig ecfg;
            ecfg.format = ExportFormat::mp4_h264_mf;
            ecfg.width = 320;
            ecfg.height = 180;
            ecfg.fps = 30;
            ecfg.include_game_audio = true;
            require(exporter.start_export(mc_seq, tmap, cmap, ecfg, out_real), "Real multicam export must start.");
            for (int w = 0; w < 250 && exporter.progress().running; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            require(exporter.progress().finished && exporter.progress().succeeded, "Real multicam export must succeed.");
            require(probe_mp4_metadata(out_real).has_audio, "Real multicam export must keep master audio across silent B-cam.");

            RgbaFrame f_wide, f_bcam;
            require(decode_mp4_frame_at(out_real, 100ms, 320, 180, f_wide) && f_wide.valid(), "Decode wide cut.");
            require(decode_mp4_frame_at(out_real, 450ms, 320, 180, f_bcam) && f_bcam.valid(), "Decode b-cam cut.");
            // Sample center pixel (x=80, y=90) in wide (Blue > Red) vs B-cam (Red > Blue).
            const std::size_t px = (90ULL * 320ULL + 80ULL) * 4ULL;
            require(f_wide.pixels[px + 2] > f_wide.pixels[px + 0] + 40, "Clip 1 wide left half must remain blue.");
            require(f_bcam.pixels[px + 0] > f_bcam.pixels[px + 2] + 60, "Clip 2 B-cam must switch to red video.");
        }

        // Case B: Virtual crop camera cut (left half blue vs cropped right-half green)
        {
            EditSequence v_seq;
            v_seq.append(EditClip{"vc1", "take-mc", 500ms, 0s, 300ms, "wide", "Wide", 1.0, 1.0F, 1.0F, false, {}, {}});
            v_seq.append(EditClip{"vc2", "take-mc", 500ms, 0s, 300ms, "speaker-b", "VCamB", 1.0, 1.0F, 1.0F, false, {}, {}});
            std::unordered_map<std::string, std::filesystem::path> tmap{{"take-mc", master_mp4}};
            std::unordered_map<std::string, ExportCameraSource> vcmap{
                {"take-mc|wide", ExportCameraSource{master_mp4, 0.0F, 0.0F, 1.0F, 1.0F}},
                {"take-mc|speaker-b", ExportCameraSource{master_mp4, 0.58F, 0.15F, 0.96F, 0.85F}},
            };
            const auto out_vcam = mc_dir / "exported_vcam_crop.mp4";
            VideoExporter exporter;
            ExportConfig ecfg;
            ecfg.format = ExportFormat::mp4_h264_mf;
            ecfg.width = 320;
            ecfg.height = 180;
            ecfg.fps = 30;
            ecfg.include_game_audio = false;
            require(exporter.start_export(v_seq, tmap, vcmap, ecfg, out_vcam), "Virtual crop export must start.");
            for (int w = 0; w < 250 && exporter.progress().running; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            require(exporter.progress().finished && exporter.progress().succeeded, "Virtual crop export must succeed.");

            RgbaFrame f1, f2;
            require(decode_mp4_frame_at(out_vcam, 100ms, 320, 180, f1) && f1.valid(), "Decode wide vcam.");
            require(decode_mp4_frame_at(out_vcam, 450ms, 320, 180, f2) && f2.valid(), "Decode cropped vcam.");
            const std::size_t px = (90ULL * 320ULL + 80ULL) * 4ULL;
            require(f1.pixels[px + 2] > f1.pixels[px + 1] + 40, "Un-cropped left must be blue.");
            require(f2.pixels[px + 1] > f2.pixels[px + 2] + 40, "Cropped right half must shift green onto left side.");
        }
    }

    void track_d_creator_finishing_tests(const std::filesystem::path& directory)
    {
        // 1. ExportConfig INI roundtrip with finishing fields + 16:10 1920x1200 support.
        const auto ini_path = directory / "track_d_settings.ini";
        DirectorSettings s;
        s.export_config.width = 1920;
        s.export_config.height = 1200;
        s.export_config.master_fade_in_sec = 0.75F;
        s.export_config.master_fade_out_sec = 1.25F;
        s.export_config.title_text = "WHITERUN GATE - SCENE 1";
        s.export_config.title_subtitle = "85MM F/1.8 + WASAPI 48KHZ";
        s.export_config.title_start_sec = 1.25F;
        s.export_config.title_duration_sec = 4.5F;
        s.export_config.title_fade_sec = 0.5F;
        s.export_config.title_position = 5; // Top-Right
        s.export_config.title_offset_x_pct = -4.0F;
        s.export_config.title_offset_y_pct = 3.5F;
        s.export_config.title_scale = 1.25F;
        s.export_config.title_box_opacity = 0.65F;
        s.export_config.title_accent_theme = 1; // Slate Blue
        s.export_config.title_safe_margin = false;
        save_director_settings(s, ini_path);

        const DirectorSettings loaded = load_director_settings(ini_path);
        require(loaded.export_config.width == 1920 && loaded.export_config.height == 1200 &&
                std::abs(loaded.export_config.master_fade_in_sec - 0.75F) < 0.02F &&
                std::abs(loaded.export_config.master_fade_out_sec - 1.25F) < 0.02F &&
                loaded.export_config.title_text == "WHITERUN GATE - SCENE 1" &&
                loaded.export_config.title_subtitle == "85MM F/1.8 + WASAPI 48KHZ" &&
                std::abs(loaded.export_config.title_start_sec - 1.25F) < 0.05F &&
                std::abs(loaded.export_config.title_duration_sec - 4.5F) < 0.05F &&
                std::abs(loaded.export_config.title_fade_sec - 0.5F) < 0.05F &&
                loaded.export_config.title_position == 5 &&
                std::abs(loaded.export_config.title_offset_x_pct + 4.0F) < 0.1F &&
                std::abs(loaded.export_config.title_offset_y_pct - 3.5F) < 0.1F &&
                std::abs(loaded.export_config.title_scale - 1.25F) < 0.05F &&
                std::abs(loaded.export_config.title_box_opacity - 0.65F) < 0.05F &&
                loaded.export_config.title_accent_theme == 1 &&
                !loaded.export_config.title_safe_margin,
                "Track D ExportConfig finishing & Lower-Third Studio fields must roundtrip cleanly through INI.");

        // 2. Bitmap Lower-Third Studio pixel validation across all 9 grid slots, 2 lines, symbols, and 0 box opacity.
        for (int pos = 0; pos <= 8; ++pos) {
            RgbaFrame slate;
            render_slate_rgba_frame(640, 480, 0x203040U, 0.0, slate);
            const RgbaFrame before = slate;
            TitleOverlaySpec spec;
            spec.headline = "SKYRIM + RACK #1";
            spec.subtitle = "100% & 50% SAFE [REC]";
            spec.position_mode = pos;
            spec.accent_theme = pos % 4;
            spec.box_opacity = (pos == 8) ? 0.0F : 0.72F;
            burn_title_overlay_rgba(slate, spec, 1.0F);
            int changed_px = 0;
            int min_x = 640, max_x = -1, min_y = 480, max_y = -1;
            for (int y = 0; y < 480; ++y) {
                for (int x = 0; x < 640; ++x) {
                    const std::size_t idx = (static_cast<std::size_t>(y) * 640ULL + static_cast<std::size_t>(x)) * 4ULL;
                    if (slate.pixels[idx] != before.pixels[idx] ||
                        slate.pixels[idx + 1] != before.pixels[idx + 1] ||
                        slate.pixels[idx + 2] != before.pixels[idx + 2]) {
                        ++changed_px;
                        min_x = std::min(min_x, x);
                        max_x = std::max(max_x, x);
                        min_y = std::min(min_y, y);
                        max_y = std::max(max_y, y);
                    }
                }
            }
            require(changed_px > 250, "Lower-Third Studio overlay must render headline, subtitle, and glyphs.");
            if (pos == 4) { // Top-Left
                require(min_x < 200 && max_y < 240, "Top-Left slot must anchor in upper-left quadrant.");
            } else if (pos == 3) { // Bottom-Right
                require(min_x > 260 && min_y > 240, "Bottom-Right slot must anchor in lower-right quadrant.");
            }
        }

        // 3. Full VideoExporter finishing roundtrip: master fade-in/out + title overlay + audio fade.
        const auto td_dir = directory / "track_d_finishing";
        std::filesystem::create_directories(td_dir);
        const auto src_mp4 = td_dir / "bright_src.mp4";
        {
            VideoRecorder rec;
            VideoRecorderConfig cfg;
            cfg.target_width = 320;
            cfg.target_height = 240;
            cfg.fps = 30;
            cfg.bitrate_bps = 1'500'000U;
            cfg.enable_audio = true;
            require(rec.start(src_mp4, cfg), "Track D bright test MP4 must start.");
            std::vector<std::uint8_t> bgra(320ULL * 240ULL * 4ULL, 255);
            for (std::size_t p = 0; p < 320ULL * 240ULL; ++p) {
                bgra[p * 4ULL + 0] = 20;  // B
                bgra[p * 4ULL + 1] = 30;  // G
                bgra[p * 4ULL + 2] = 210; // R (distinct bright red/orange)
            }
            std::vector<std::int16_t> pcm(1600ULL * 2ULL, 0);
            for (std::size_t i = 0; i < 1600ULL; ++i) {
                const auto v = static_cast<std::int16_t>(
                    std::lround(16000.0 * std::sin(2.0 * 3.14159265 * 440.0 * static_cast<double>(i) / 48000.0)));
                pcm[i * 2ULL] = v;
                pcm[i * 2ULL + 1ULL] = v;
            }
            for (int f = 0; f < 30; ++f) {
                require(rec.push_cpu_frame(bgra.data(), 320, 240, 320 * 4, true, static_cast<std::int64_t>(f) * 33'333LL),
                        "Bright frame push.");
                (void)rec.push_audio_pcm(pcm.data(), 1600ULL, false);
            }
            std::uint64_t b = 0;
            require(rec.stop(&b) && b > 0, "Bright source MP4 must finalize.");
        }

        EditSequence fseq;
        fseq.append(EditClip{"fc1", "take-bright", 1s, 0s, 1s, "wide", "Scene", 1.0, 1.0F, 1.0F, false, {}, {}});
        std::unordered_map<std::string, std::filesystem::path> tmap{{"take-bright", src_mp4}};
        const auto out_fin = td_dir / "finished_1200p_ratio.mp4";
        VideoExporter exporter;
        ExportConfig ecfg;
        ecfg.format = ExportFormat::mp4_h264_mf;
        ecfg.width = 320;
        ecfg.height = 200; // 16:10 aspect ratio matching 1920x1200
        ecfg.fps = 30;
        ecfg.include_game_audio = true;
        ecfg.master_fade_in_sec = 0.25F;
        ecfg.master_fade_out_sec = 0.25F;
        ecfg.title_text = "TEST SCENE";
        ecfg.title_duration_sec = 0.80F;
        ecfg.title_position = 0;
        require(exporter.start_export(fseq, tmap, ecfg, out_fin), "Track D export must start.");
        for (int w = 0; w < 250 && exporter.progress().running; ++w) {
            std::this_thread::sleep_for(20ms);
        }
        require(exporter.progress().finished && exporter.progress().succeeded, "Track D finished export must succeed.");

        RgbaFrame f_start, f_mid, f_end;
        require(decode_mp4_frame_at(out_fin, 0ms, 320, 200, f_start) && f_start.valid(), "Decode t=0.");
        require(decode_mp4_frame_at(out_fin, 500ms, 320, 200, f_mid) && f_mid.valid(), "Decode t=500ms.");
        require(decode_mp4_frame_at(out_fin, 980ms, 320, 200, f_end) && f_end.valid(), "Decode t=980ms.");

        auto avg_luma = [](const RgbaFrame& fr) -> double {
            double sum = 0.0;
            for (std::size_t i = 0; i < fr.pixels.size(); i += 4ULL) {
                sum += (fr.pixels[i] + fr.pixels[i + 1] + fr.pixels[i + 2]) / 3.0;
            }
            return sum / static_cast<double>(fr.width * fr.height);
        };
        require(avg_luma(f_start) < 25.0 && avg_luma(f_mid) > 55.0 && avg_luma(f_end) < 35.0,
                "Master Fade-In and Fade-Out must darken opening/closing video frames relative to midpoint.");

        std::vector<std::int16_t> dec_pcm;
        require(decode_mp4_audio_segment(out_fin, 0s, 950ms, dec_pcm) && dec_pcm.size() > 48000ULL,
                "Finished MP4 must contain AAC audio track.");
        auto rms_window = [&](std::size_t start_frame, std::size_t frames) -> double {
            double acc = 0.0;
            const std::size_t limit = std::min(dec_pcm.size() / 2ULL, start_frame + frames);
            for (std::size_t i = start_frame; i < limit; ++i) {
                const double s_val = static_cast<double>(dec_pcm[i * 2ULL]);
                acc += s_val * s_val;
            }
            return (limit > start_frame) ? std::sqrt(acc / static_cast<double>(limit - start_frame)) : 0.0;
        };
        require(rms_window(0U, 2400U) < rms_window(18000U, 4800U) * 0.5,
                "Master audio fade-in must attenuate opening RMS below mid-clip level.");

        // 4. Verify resolve_unique_export_path() and VideoExporter::cancel() partial-MP4 cleanup.
        const auto unique_base = td_dir / "existing.mp4";
        {
            std::ofstream f(unique_base, std::ios::binary);
            f << "occupied";
        }
        const auto resolved_next = resolve_unique_export_path(unique_base, false);
        require(resolved_next.filename() == "existing (1).mp4",
                "resolve_unique_export_path must auto-number occupied filenames.");

        const auto cancel_mp4 = td_dir / "cancelled_export.mp4";
        {
            VideoExporter cancel_exp;
            EditSequence long_seq;
            for (int c = 0; c < 12; ++c) {
                long_seq.append(EditClip{"cc-" + std::to_string(c), "take-bright", 1s, 0s, 1s,
                                         "wide", "Scene", 1.0, 1.0F, 1.0F, false, {}, {}});
            }
            ExportConfig ccfg;
            ccfg.format = ExportFormat::mp4_h264_mf;
            ccfg.width = 640;
            ccfg.height = 400;
            ccfg.fps = 30;
            ccfg.include_game_audio = true;
            require(cancel_exp.start_export(long_seq, tmap, ccfg, cancel_mp4),
                    "Cancellable export must start.");
            std::this_thread::sleep_for(15ms);
            cancel_exp.cancel();
            for (int w = 0; w < 250 && cancel_exp.progress().running; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            const auto cprog = cancel_exp.progress();
            require(cprog.finished && !cprog.succeeded,
                    "Cancelled export must finish with succeeded=false.");
            std::error_code exist_ec;
            require(!std::filesystem::exists(cancel_mp4, exist_ec),
                    "Cancelled MP4 export must remove any partial output file.");
        }

        // 5. Verify delayed Lower-Third start window (title_start_sec = 0.50s): silent before, visible after.
        {
            const auto out_delay = td_dir / "delayed_title.mp4";
            VideoExporter delay_exp;
            ExportConfig dcfg;
            dcfg.format = ExportFormat::mp4_h264_mf;
            dcfg.width = 320;
            dcfg.height = 200;
            dcfg.fps = 30;
            dcfg.include_game_audio = false;
            dcfg.title_text = "DELAYED SLATE";
            dcfg.title_start_sec = 0.50F;
            dcfg.title_duration_sec = 0.45F;
            dcfg.title_fade_sec = 0.05F;
            dcfg.title_position = 7; // Dead center
            require(delay_exp.start_export(fseq, tmap, dcfg, out_delay),
                    "Delayed-title export must start.");
            for (int w = 0; w < 250 && delay_exp.progress().running; ++w) {
                std::this_thread::sleep_for(20ms);
            }
            require(delay_exp.progress().finished && delay_exp.progress().succeeded,
                    "Delayed-title export must succeed.");
            RgbaFrame f_early, f_late;
            require(decode_mp4_frame_at(out_delay, 100ms, 320, 200, f_early) && f_early.valid() &&
                        decode_mp4_frame_at(out_delay, 700ms, 320, 200, f_late) && f_late.valid(),
                    "Delayed-title frames must decode.");
            auto center_contrast = [](const RgbaFrame& fr) -> double {
                double min_l = 255.0, max_l = 0.0;
                for (int y = 75; y < 125; ++y) {
                    for (int x = 80; x < 240; ++x) {
                        const std::size_t idx = (static_cast<std::size_t>(y) * 320ULL + static_cast<std::size_t>(x)) * 4ULL;
                        const double l = (fr.pixels[idx] + fr.pixels[idx + 1] + fr.pixels[idx + 2]) / 3.0;
                        min_l = std::min(min_l, l);
                        max_l = std::max(max_l, l);
                    }
                }
                return max_l - min_l;
            };
            require(center_contrast(f_early) < 15.0 && center_contrast(f_late) > 50.0,
                    "Delayed Lower-Third must stay hidden at t=100ms and render cleanly at t=700ms.");
        }
    }

    void phase2_camera_operator_tests()
    {
        CameraRig rig{"wide", "Wide two-shot", "scene_origin", Vector3{0.0F, -300.0F, 150.0F}, {}, 70.0F, "follow"};
        const CameraRig baseline = rig;
        CameraOperatorState state;
        state.active = true;
        state.view_mode = CameraViewMode::first_person;

        SolvedCameraPose world_pose = solve_camera_rig_pose(rig, nullptr, Vector3{}, 0.0);

        // 1. 1st-person WASD movement & floor clearance.
        CameraOperatorInput move_in;
        move_in.move_forward = 1.0F;
        move_in.move_right = 0.5F;
        move_in.move_up = -10.0F;
        step_camera_operator(state, rig, baseline, world_pose, move_in, 0.25F);
        require(rig.offset.y > baseline.offset.y && rig.offset.x > baseline.offset.x && rig.offset.z >= 24.0F,
                "1st-person WASD must advance rig offset cleanly and clamp above floor.");

        // 2. Shift+Ctrl+F + Scroll = Focus Pull; Shift+Ctrl+V + Scroll = Stop Pull; Shift+Ctrl+Z + Scroll = 8-200mm Lens Zoom.
        require(focal_length_mm_to_fov_deg(8.0F) > 130.0F && focal_length_mm_to_fov_deg(200.0F) < 12.0F,
                "8mm lens must be ultra-wide (>130 deg) and 200mm lens telephoto (<12 deg).");
        for (const float mm : {8.0F, 35.0F, 50.0F, 200.0F}) {
            const float fov = focal_length_mm_to_fov_deg(mm);
            const float rt_mm = fov_deg_to_focal_length_mm(fov);
            require(std::abs(rt_mm - mm) < 0.25F, "Focal length <-> FOV conversion must round-trip cleanly.");
        }
        require(std::abs(step_focal_length_mm(35.0F, 1.0F) - 40.0F) < 1e-3F &&
                std::abs(step_focal_length_mm(35.0F, -1.0F) - 32.0F) < 1e-3F,
                "Single wheel step from 35mm prime must detent to exact 40mm / 32mm cinema primes.");

        const float initial_focus = state.lens.focus_distance;
        CameraOperatorInput focus_scroll;
        focus_scroll.shift_held = true;
        focus_scroll.ctrl_held = true;
        focus_scroll.focus_chord_held = true;
        focus_scroll.select_focus_mode_pressed = true;
        focus_scroll.wheel_steps = 2.0F;
        step_camera_operator(state, rig, baseline, world_pose, focus_scroll, 0.016F);
        require(state.wheel_mode == OperatorWheelMode::focus && state.lens.enabled && !state.lens.auto_focus &&
                state.lens.focus_distance > initial_focus,
                "Shift+Ctrl+F + scroll must pull focus distance manually.");

        const float initial_stop = state.lens.f_stop;
        CameraOperatorInput stop_scroll;
        stop_scroll.shift_held = true;
        stop_scroll.ctrl_held = true;
        stop_scroll.stops_chord_held = true;
        stop_scroll.select_stops_mode_pressed = true;
        stop_scroll.wheel_steps = 2.0F; // open up aperture (lower f-number)
        step_camera_operator(state, rig, baseline, world_pose, stop_scroll, 0.016F);
        require(state.wheel_mode == OperatorWheelMode::stops && state.lens.f_stop < initial_stop,
                "Shift+Ctrl+V + scroll upward must open lens aperture (lower f-number).");

        // Latched STOPS mode stays active for plain scroll in 1st-person until changed.
        const float latched_stop = state.lens.f_stop;
        CameraOperatorInput latched_stop_scroll;
        latched_stop_scroll.wheel_steps = -1.0F;
        step_camera_operator(state, rig, baseline, world_pose, latched_stop_scroll, 0.016F);
        require(state.lens.f_stop > latched_stop,
                "Latched STOPS wheel mode must continue adjusting stops on plain scroll.");

        // Shift+Ctrl+Z + Scroll zooms 8mm..200mm and solver preserves widened 10..135 deg FOV.
        rig.fov_degrees = focal_length_mm_to_fov_deg(50.0F);
        CameraOperatorInput zoom_in_scroll;
        zoom_in_scroll.shift_held = true;
        zoom_in_scroll.ctrl_held = true;
        zoom_in_scroll.zoom_chord_held = true;
        zoom_in_scroll.select_zoom_mode_pressed = true;
        zoom_in_scroll.wheel_steps = 30.0F; // clamp cleanly to 200mm
        step_camera_operator(state, rig, baseline, world_pose, zoom_in_scroll, 0.016F);
        require(state.wheel_mode == OperatorWheelMode::zoom &&
                std::abs(fov_deg_to_focal_length_mm(rig.fov_degrees) - 200.0F) < 0.25F,
                "Shift+Ctrl+Z + scroll up must zoom cleanly to 200mm maximum.");
        const SolvedCameraPose tele_pose = solve_camera_rig_pose(rig, nullptr, Vector3{}, 0.0);
        require(tele_pose.fov_degrees < 12.0F, "CameraRigSolver must preserve 200mm telephoto FOV without clipping.");

        CameraOperatorInput zoom_out_scroll;
        zoom_out_scroll.wheel_steps = -60.0F; // latched ZOOM mode clamps cleanly to 8mm
        step_camera_operator(state, rig, baseline, world_pose, zoom_out_scroll, 0.016F);
        require(std::abs(fov_deg_to_focal_length_mm(rig.fov_degrees) - 8.0F) < 0.25F,
                "Latched ZOOM wheel mode must zoom wide cleanly to 8mm minimum.");
        const SolvedCameraPose wide_pose = solve_camera_rig_pose(rig, nullptr, Vector3{}, 0.0);
        require(wide_pose.fov_degrees > 130.0F, "CameraRigSolver must preserve 8mm wide FOV without clipping.");

        // 3. Switch to 3rd-person (F) -> plain scroll zooms observer distance, while zoom_chord_held + scroll zooms lens.
        CameraOperatorInput toggle_3p;
        toggle_3p.toggle_view_pressed = true;
        step_camera_operator(state, rig, baseline, world_pose, toggle_3p, 0.016F);
        require(state.view_mode == CameraViewMode::third_person, "F hotkey must toggle to 3rd-person view.");

        const float obs_dist0 = state.observer.distance;
        CameraOperatorInput zoom_3p;
        zoom_3p.wheel_steps = 2.0F;
        step_camera_operator(state, rig, baseline, world_pose, zoom_3p, 0.016F);
        require(state.observer.distance < obs_dist0,
                "3rd-person plain scroll up must zoom observer closer to the 3D camera rig.");

        const float lens_fov_before_3p_chord = rig.fov_degrees;
        CameraOperatorInput zoom_lens_in_3p;
        zoom_lens_in_3p.shift_held = true;
        zoom_lens_in_3p.ctrl_held = true;
        zoom_lens_in_3p.zoom_chord_held = true;
        zoom_lens_in_3p.wheel_steps = 4.0F;
        step_camera_operator(state, rig, baseline, world_pose, zoom_lens_in_3p, 0.016F);
        require(rig.fov_degrees < lens_fov_before_3p_chord,
                "Shift+Ctrl+Z + scroll in 3rd-person must zoom the rig lens focal length.");

        // 4. Dedicated hotkeys ([ / ] focus, - / = stops) & Reset (R).
        CameraOperatorInput hotkey_in;
        hotkey_in.stop_down_pressed = true;
        const float pre_stop_down = state.lens.f_stop;
        step_camera_operator(state, rig, baseline, world_pose, hotkey_in, 0.016F);
        require(state.lens.f_stop > pre_stop_down, "Stop-down hotkey must increase f-number.");

        CameraOperatorInput rst_in;
        rst_in.reset_rig_pressed = true;
        step_camera_operator(state, rig, baseline, world_pose, rst_in, 0.016F);
        require(std::abs(rig.offset.y - baseline.offset.y) < 1e-4F && !state.lens.enabled,
                "R hotkey must reset rig transform and neutral lens state.");

        // 5. ImageSpace Lens physics & 3rd-person observer pose & projection + prop wireframe.
        LensSettings bright_shallow{true, false, 150.0F, 1.4F, 1.0F};
        const LensImageSpaceParams lp_open = compute_lens_imagespace_params(bright_shallow, 300.0F);
        LensSettings dark_deep{true, false, 150.0F, 16.0F, 1.0F};
        const LensImageSpaceParams lp_closed = compute_lens_imagespace_params(dark_deep, 300.0F);
        require(lp_open.brightness_mult > lp_closed.brightness_mult &&
                lp_open.dof_strength > lp_closed.dof_strength &&
                lp_open.dof_range < lp_closed.dof_range,
                "Wider aperture (f/1.4) must yield brighter exposure, stronger blur, and shallower focus range than f/16.");

        LensSettings same_stop_lens{true, false, 200.0F, 2.8F, 1.0F};
        const LensImageSpaceParams lp_wide = compute_lens_imagespace_params(same_stop_lens, 200.0F, 8.0F);
        const LensImageSpaceParams lp_tele = compute_lens_imagespace_params(same_stop_lens, 200.0F, 200.0F);
        require(lp_tele.dof_range < lp_wide.dof_range && lp_tele.dof_strength > lp_wide.dof_strength,
                "200mm telephoto lens must produce shallower DoF range and stronger bokeh than 8mm ultra-wide at equal f/2.8.");

        const SolvedCameraPose obs_pose = solve_third_person_observer_pose(world_pose, state.observer);
        require(obs_pose.anchor_resolved && obs_pose.position.z >= world_pose.position.z - 16.0F,
                "3rd-person observer camera pose must orbit cleanly above floor.");

        WorldProjectionMatrix proj;
        proj.valid = true;
        proj.m[0][0] = 1.0F;
        proj.m[1][1] = 1.0F;
        proj.m[2][2] = 0.5F;
        proj.m[2][3] = 0.5F;
        proj.m[3][3] = 1.0F;
        const ProjectedScreenPoint center = project_world_point(proj, Vector3{0.0F, 0.0F, 0.0F}, 1920.0F, 1080.0F);
        require(center.visible && std::abs(center.x - 960.0F) < 1.0F && std::abs(center.y - 540.0F) < 1.0F,
                "project_world_point must center world origin on ImGui screen canvas.");

        const auto prop_segs = build_camera_prop_wireframe(world_pose, 200.0F);
        require(prop_segs.size() >= 36U, "Camera prop wireframe must include body, matte box, tripod, frustum, and focus plane.");
    }

    void phase3_lockoff_and_still_media_tests(const std::filesystem::path& directory)
    {
        // 1. 1-4 Camera Setup validation (1 camera valid, 0 or 5 rejected).
        const auto builtins = builtin_profiles();
        CameraProfile single_cam = custom_copy(builtins[0], "solo-cam", "Solo Cam");
        single_cam.rigs.resize(1);
        validate_profile(single_cam);
        CameraProfile five_cam = custom_copy(builtins[0], "five-cam", "Five Cam");
        for (int idx = 3; idx <= 5; ++idx) {
            five_cam.rigs.push_back(five_cam.rigs[0]);
            five_cam.rigs.back().id = "camera-" + std::to_string(idx);
            five_cam.rigs.back().role = "Camera " + std::to_string(idx);
        }
        rejects([&]() { validate_profile(five_cam); });

        // 2. WIC atomic PNG screenshot write -> probe -> decode -> downscale -> VideoExporter still clip MP4.
        RgbaFrame shot;
        shot.width = 320;
        shot.height = 180;
        shot.pixels.resize(static_cast<std::size_t>(shot.width) * static_cast<std::size_t>(shot.height) * 4ULL, 0U);
        for (int y = 0; y < shot.height; ++y) {
            for (int x = 0; x < shot.width; ++x) {
                const std::size_t off = (static_cast<std::size_t>(y) * 320ULL + static_cast<std::size_t>(x)) * 4ULL;
                shot.pixels[off + 0] = static_cast<std::uint8_t>((x * 255) / shot.width);
                shot.pixels[off + 1] = static_cast<std::uint8_t>((y * 255) / shot.height);
                shot.pixels[off + 2] = 190U;
                shot.pixels[off + 3] = 255U;
            }
        }
        const auto shot_path = directory / "screencapture-000.png";
        std::string png_err;
        require(write_png_rgba_atomic(shot, shot_path, &png_err),
                ("write_png_rgba_atomic failed: " + png_err).c_str());
        const PngMetadata pmeta = probe_png_metadata(shot_path);
        require(pmeta.valid && pmeta.width == 320 && pmeta.height == 180 && pmeta.byte_size > 100ULL,
                "probe_png_metadata must report valid dimensions and non-zero byte size.");

        RgbaFrame scaled_png;
        require(read_png_rgba(shot_path, 160, 90, scaled_png, &png_err),
                ("read_png_rgba failed: " + png_err).c_str());
        require(scaled_png.valid() && scaled_png.width == 160 && scaled_png.height == 90,
                "read_png_rgba must preserve aspect ratio downscale cleanly.");

        Mp4FrameCache cache;
        RgbaFrame cached_png;
        require(cache.decode_at(shot_path, Timestamp::zero(), 320, 180, cached_png) &&
                cached_png.valid() && cached_png.width == 320 && cached_png.height == 180,
                "Mp4FrameCache::decode_at must decode .png still frames for NLE & VideoExporter.");

        EditSequence still_seq;
        EditClip still_clip;
        still_clip.id = "cut-still-1";
        still_clip.take_id = "screencapture-000";
        still_clip.camera_id = "wide";
        still_clip.label = "Screenshot";
        still_clip.take_duration = Timestamp{std::chrono::seconds{60}};
        still_clip.source_in = Timestamp::zero();
        still_clip.source_out = Timestamp{std::chrono::milliseconds{500}};
        still_seq.append(still_clip);

        ExportConfig exp_cfg;
        exp_cfg.width = 640;
        exp_cfg.height = 360;
        exp_cfg.fps = 24;
        exp_cfg.include_game_audio = false;
        const auto out_mp4 = directory / "still_timeline_export.mp4";
        VideoExporter exporter;
        std::unordered_map<std::string, std::filesystem::path> tmap;
        tmap.emplace("screencapture-000", shot_path);
        require(exporter.start_export(still_seq, tmap, exp_cfg, out_mp4),
                "VideoExporter must start exporting timeline containing a PNG still clip.");
        for (int w = 0; w < 250 && exporter.progress().running; ++w) {
            std::this_thread::sleep_for(20ms);
        }
        const auto eprog = exporter.progress();
        require(eprog.finished && eprog.succeeded,
                ("PNG still timeline export failed: " + eprog.message).c_str());
        const Mp4Metadata exp_meta = probe_mp4_metadata(out_mp4);
        require(exp_meta.valid && exp_meta.width == 640 && exp_meta.height == 360,
                "Exported MP4 from PNG still clip must be valid 640x360 video.");

        // 3. StorageConfig::screenshots_folder INI round-trip.
        DirectorSettings s;
        s.storage_config.screenshots_folder = "D:\\Captures\\SkyrimShots";
        const auto ini_path = directory / "screenshots_test.ini";
        save_director_settings(s, ini_path);
        const DirectorSettings s2 = load_director_settings(ini_path);
        require(s2.storage_config.screenshots_folder == s.storage_config.screenshots_folder,
                "ScreenshotsFolder must persist in SkyrimCinema.ini.");

        // 4. Camera Lock-Off blocks rig mutations while allowing 1st/3rd toggle & 3P orbit.
        CameraRig rig{"wide", "Wide", "player", Vector3{0.0F, -250.0F, 140.0F}, {}, 55.0F, "follow"};
        const CameraRig baseline = rig;
        CameraOperatorState op;
        op.active = true;
        CameraSlotLockState lock;
        lock.world_lock = true;
        const SolvedCameraPose world_pose = solve_camera_rig_pose(rig, nullptr, Vector3{100.0F, 200.0F, 10.0F}, 0.0);

        CameraOperatorInput lock_in;
        lock_in.toggle_lock_pressed = true;
        step_camera_operator(op, rig, baseline, world_pose, lock_in, 0.016F, &lock);
        require(lock.locked &&
                std::abs(lock.locked_world_pos.x - world_pose.position.x) < 1e-3F &&
                std::abs(lock.locked_world_pos.y - world_pose.position.y) < 1e-3F,
                "L lock-off must engage lock and capture current world pose.");

        const Vector3 locked_off = rig.offset;
        const float locked_fov = rig.fov_degrees;
        CameraOperatorInput blocked_moves;
        blocked_moves.move_forward = 1.0F;
        blocked_moves.look_dx_px = 40.0F;
        blocked_moves.zoom_chord_held = true;
        blocked_moves.wheel_steps = 4.0F;
        blocked_moves.toggle_view_pressed = true;
        step_camera_operator(op, rig, baseline, world_pose, blocked_moves, 0.25F, &lock);
        require(op.view_mode == CameraViewMode::third_person &&
                std::abs(rig.offset.y - locked_off.y) < 1e-4F &&
                std::abs(rig.fov_degrees - locked_fov) < 1e-4F,
                "Locked camera must block WASD/zoom edits while still allowing F view toggle.");

        const float obs_yaw0 = op.observer.yaw_offset_rad;
        CameraOperatorInput orbit_3p;
        orbit_3p.look_dx_px = 50.0F;
        step_camera_operator(op, rig, baseline, world_pose, orbit_3p, 0.016F, &lock);
        require(op.observer.yaw_offset_rad > obs_yaw0,
                "3rd-person observer orbit must continue working while camera is locked off.");

        CameraOperatorInput unlock_and_move;
        unlock_and_move.toggle_lock_pressed = true;
        unlock_and_move.move_forward = 1.0F;
        step_camera_operator(op, rig, baseline, world_pose, unlock_and_move, 0.25F, &lock);
        require(!lock.locked && std::hypot(rig.offset.x - locked_off.x, rig.offset.y - locked_off.y) > 5.0F,
                "Unlocking camera must immediately restore WASD movement.");

        CameraProfile custom_label_profile = custom_copy(builtin_profiles()[0], "custom-label-test", "Custom Label");
        custom_label_profile.rigs[0].role = "Hero Master Close-Up";
        validate_profile(custom_label_profile);

        VideoPlayer empty_player;
        RgbaFrame copied_frame;
        require(!empty_player.copy_current_frame(copied_frame),
                "copy_current_frame must return false cleanly when no decoded NLE frame is loaded.");

        // 4. Built-in profiles remain immutable on disk, while live blocking tweaks
        // run safely against a working-session snapshot during Start Take.
        CameraProfile modified_builtin = builtins[0];
        modified_builtin.rigs[0].offset.y += 45.0F;
        modified_builtin.rigs[0].fov_degrees = 38.0F;
        require(!run_preflight(modified_builtin, ready_conditions()).ready(),
                "Direct mutation of a built-in profile must remain blocked by validate_profile.");
        CameraProfile session_snap = modified_builtin;
        session_snap.id = "session-" + modified_builtin.id;
        session_snap.builtin = false;
        require(run_preflight(session_snap, ready_conditions()).ready(),
                "Working-session snapshot of a tweaked built-in profile must pass preflight.");
        session_snap.rigs[0].fov_degrees = 0.0F;
        require(!run_preflight(session_snap, ready_conditions()).ready(),
                "Working-session snapshot must still reject out-of-bounds FOV/rig errors.");
    }

    void dev_scenario_tests(const std::filesystem::path& directory)
    {
        // Locate scripts/dev_scenarios from CWD or ancestor directory
        std::filesystem::path dev_dir;
        for (std::filesystem::path cur = std::filesystem::current_path();
             !cur.empty(); cur = cur.parent_path()) {
            const auto cand = cur / "scripts" / "dev_scenarios";
            std::error_code ec;
            if (std::filesystem::exists(cand / "dev-test-rig.json", ec)) {
                dev_dir = cand;
                break;
            }
            if (cur == cur.parent_path()) {
                break;
            }
        }
        require(!dev_dir.empty(), "Could not locate scripts/dev_scenarios directory.");

        const CameraProfile dev_rig = load_profile(dev_dir / "dev-test-rig.json");
        require(!dev_rig.builtin && dev_rig.rigs.size() == 2U,
                "dev-test-rig.json must load cleanly as a 2-camera custom profile.");

        const DevScenario sc1 =
            load_dev_scenario(dev_dir / "demo_01_tracking_zoom_rackfocus.json");
        require(sc1.autoload_save == "most_recent" &&
                sc1.profile_id == "dev-test-rig" && sc1.walkable_follow &&
                sc1.keyframes.size() == 4U && !sc1.lower_third_text.empty() &&
                !sc1.lower_third_subtitle.empty() &&
                std::abs(sc1.lower_third_start_sec - 0.5F) < 0.01F,
                "demo_01 DEV scenario failed to load expected metadata and lower-third slate.");

        const DevScenario sc2 =
            load_dev_scenario(dev_dir / "demo_02_freecam_dolly_multicam.json");
        require(sc2.keyframes.size() == 4U && sc2.keyframes[2].switch_rig_index == 1,
                "demo_02 DEV scenario failed to load expected multi-cam rig switch.");

        // Keyframe smoothstep evaluation at t=0, midpoint t=7.5s, and rig switch t=16s
        CameraRig rig = dev_rig.rigs[0];
        const CameraRig baseline = dev_rig.rigs[0];
        LensSettings lens{true, false, sc1.initial_focus_distance, sc1.initial_f_stop, 1.0F};
        int active_idx = 0;

        evaluate_dev_scenario_at(sc1, 0.0, baseline, rig, lens, active_idx);
        require(std::abs(fov_deg_to_focal_length_mm(rig.fov_degrees) - 24.0F) < 0.5F &&
                std::abs(lens.focus_distance - 180.0F) < 0.5F &&
                std::abs(lens.f_stop - 5.6F) < 0.1F,
                "At t=0s, scenario 1 must hold initial 24mm / 180u / f/5.6 optics.");

        evaluate_dev_scenario_at(sc1, 7.5, baseline, rig, lens, active_idx);
        // Smoothstep at t=0.5 equals 0.5: focal 24->50 midpoint ~37mm, focus 180->240 midpoint 210u
        require(std::abs(fov_deg_to_focal_length_mm(rig.fov_degrees) - 37.0F) < 1.0F &&
                std::abs(lens.focus_distance - 210.0F) < 1.0F &&
                rig.offset.x > baseline.offset.x + 25.0F,
                "At t=7.5s midpoint, scenario 1 must smoothly interpolate offset, zoom, and focus.");

        int switch_idx = 0;
        CameraRig rig2 = dev_rig.rigs[0];
        LensSettings lens2{true, true, sc2.initial_focus_distance, sc2.initial_f_stop, 1.0F};
        evaluate_dev_scenario_at(sc2, 16.0, dev_rig.rigs[0], rig2, lens2, switch_idx);
        require(switch_idx == 1 &&
                std::abs(fov_deg_to_focal_length_mm(rig2.fov_degrees) - 50.0F) < 0.5F,
                "At t=16s, scenario 2 must trigger switch_rig_index=1 with 50mm lens.");

        // Negative bounds & path safety tests
        const auto bad_save = directory / "bad_save.json";
        {
            std::ofstream f(bad_save, std::ios::binary);
            f << "{\"autoload_save\":\"../escape.ess\"}";
        }
        rejects([&]() { (void)load_dev_scenario(bad_save); });

        const auto bad_lens = directory / "bad_lens.json";
        {
            std::ofstream f(bad_lens, std::ios::binary);
            f << "{\"initial_focal_length_mm\":2.0}";
        }
        rejects([&]() { (void)load_dev_scenario(bad_lens); });

        const auto good_lt9 = directory / "good_lt9.json";
        {
            std::ofstream f(good_lt9, std::ios::binary);
            f << "{\"lower_third_position\":8,\"lower_third_subtitle\":\"TEST SUB\",\"lower_third_scale\":1.5}";
        }
        const DevScenario sc_lt9 = load_dev_scenario(good_lt9);
        require(sc_lt9.lower_third_position == 8 && sc_lt9.lower_third_subtitle == "TEST SUB" &&
                std::abs(sc_lt9.lower_third_scale - 1.5F) < 0.01F,
                "9-zone lower_third_position=8 and extended lower-third fields must parse cleanly.");

        const auto bad_lt9 = directory / "bad_lt9.json";
        {
            std::ofstream f(bad_lt9, std::ios::binary);
            f << "{\"lower_third_position\":9}";
        }
        rejects([&]() { (void)load_dev_scenario(bad_lt9); });
    }

    void resource_governor_tests()
    {
        ResourceGovernor gov;
        for (int i = 0; i < 120; ++i) {
            gov.record_present_ms(14.0 + static_cast<double>(i % 5));
        }

        // 1. Normal VRAM (70% of 4096 MiB)
        ResourceSample s;
        s.vram_budget_bytes = 4096ULL * 1024ULL * 1024ULL;
        s.vram_usage_bytes = (s.vram_budget_bytes * 70ULL) / 100ULL;
        s.working_set_bytes = 1200ULL * 1024ULL * 1024ULL;
        s.task_duration_us = 180ULL;
        s.hardware_h264_active = true;

        GovernorPolicy p0 = gov.evaluate(s);
        require(p0.pressure == ResourcePressure::normal && p0.target_staging_slots == 3 &&
                p0.preview_max_width == 960 && p0.exporter_yield_ms == 0 && p0.allow_new_gpu_alloc,
                "Normal headroom must keep 3 staging slots, 960x540 preview, and 0 ms yield.");
        require(p0.present_p50_ms >= 15.0 && p0.present_p99_ms <= 19.0,
                "Present percentiles must reflect recorded 14..18 ms samples.");

        // 2. Enter elevated at 86%, hold inside hysteresis band (83%)
        s.vram_usage_bytes = (s.vram_budget_bytes * 86ULL) / 100ULL;
        GovernorPolicy p1 = gov.evaluate(s);
        require(p1.pressure == ResourcePressure::elevated && p1.preview_max_width == 640 &&
                p1.exporter_yield_ms == 2 && p1.target_staging_slots == 3,
                "86% VRAM must enter elevated mode with 640x360 preview and 2 ms export yield.");

        s.vram_usage_bytes = (s.vram_budget_bytes * 83ULL) / 100ULL;
        require(gov.evaluate(s).pressure == ResourcePressure::elevated,
                "83% VRAM must remain in elevated due to 3% downward hysteresis.");

        // 3. Enter critical at 93%, hold at 90%, drop back via 88.5% -> elevated -> 80% -> normal
        s.vram_usage_bytes = (s.vram_budget_bytes * 93ULL) / 100ULL;
        GovernorPolicy p2 = gov.evaluate(s);
        require(p2.pressure == ResourcePressure::critical && p2.target_staging_slots == 2 &&
                p2.exporter_yield_ms == 4 && !p2.allow_new_gpu_alloc,
                "93% VRAM must enter critical mode with 2 slots, 4 ms yield, and alloc guard.");

        s.vram_usage_bytes = (s.vram_budget_bytes * 90ULL) / 100ULL;
        require(gov.evaluate(s).pressure == ResourcePressure::critical,
                "90% VRAM must stay critical inside 3% downward hysteresis.");

        s.vram_usage_bytes = (s.vram_budget_bytes * 885ULL) / 1000ULL;
        require(gov.evaluate(s).pressure == ResourcePressure::elevated,
                "88.5% VRAM must step down from critical to elevated.");

        s.vram_usage_bytes = (s.vram_budget_bytes * 80ULL) / 100ULL;
        require(gov.evaluate(s).pressure == ResourcePressure::normal,
                "80% VRAM must recover to normal.");

        // 4. Present frame-time thresholds tuned for 30-45 FPS legacy hardware
        for (int i = 0; i < 40; ++i) {
            gov.record_present_ms(32.0);
        }
        require(gov.evaluate(s).pressure == ResourcePressure::normal,
                "Smooth 32 ms (~31 FPS) frame times with free VRAM must remain normal.");

        for (int i = 0; i < 40; ++i) {
            gov.record_present_ms(44.0);
        }
        require(gov.evaluate(s).pressure == ResourcePressure::elevated,
                "Sustained 44 ms frame times (> 40 ms) must enter elevated yield.");

        for (int i = 0; i < 40; ++i) {
            gov.record_present_ms(58.0);
        }
        require(gov.evaluate(s).pressure == ResourcePressure::critical,
                "Sustained 58 ms frame times (> 55 ms) must trigger critical yield.");

        for (int i = 0; i < 60; ++i) {
            gov.record_present_ms(52.0);
        }
        require(gov.evaluate(s).pressure == ResourcePressure::critical,
                "52 ms frame times must hold critical inside 50 ms hysteresis band.");

        for (int i = 0; i < 80; ++i) {
            gov.record_present_ms(34.0);
        }
        require(gov.evaluate(s).pressure == ResourcePressure::normal,
                "34 ms frame times (<= 36 ms) must recover cleanly to normal.");

        // 5. CSV telemetry header & row (14 comma-separated columns)
        const std::string hdr = ResourceGovernor::format_telemetry_csv_header();
        const std::string row = ResourceGovernor::format_telemetry_csv_row(12.5, "tier4,mega", s, p2);
        const auto hdr_commas = std::count(hdr.begin(), hdr.end(), ',');
        const auto row_commas = std::count(row.begin(), row.end(), ',');
        require(hdr_commas == 13 && row_commas == 13 && row.find("tier4_mega") != std::string::npos,
                "Stress CSV header and sanitized row must contain 14 exact columns.");

        // 6. Subsystem governor setter clamping sanity checks
        VideoRecorder rec_clamp;
        rec_clamp.set_desired_staging_slots(1);
        rec_clamp.set_desired_staging_slots(5);
        VideoPlayer ply_clamp;
        ply_clamp.set_max_preview_size(640, 360);
        VideoExporter exp_clamp;
        exp_clamp.set_yield_ms(4);
        exp_clamp.set_yield_ms(99);
    }

    void input_control_recovery_tests()
    {
        constexpr std::uint32_t kMask = 0x0FFFU;
        constexpr std::uint32_t kThirdPartyBit = 0x8000U;
        constexpr std::uint32_t kThirdPartyEnabled = 0x1000U;

        // 1. Normal suspend + release restores suspended bits while leaving untouched bits alone.
        {
            ControlSuspensionTracker st{};
            std::uint32_t hw_bits = kMask | kThirdPartyEnabled; // kThirdPartyBit stays 0
            bool hw_ignore = false;
            auto apply = [&](const ControlSuspensionAction& a) {
                hw_bits &= ~a.bits_to_disable;
                hw_bits |= a.bits_to_enable;
                if (a.set_ignore_kbm) {
                    hw_ignore = a.ignore_kbm_value;
                }
            };

            apply(plan_control_suspend(st, hw_bits, hw_ignore, kMask, false));
            require(hw_ignore && (hw_bits & kMask) == 0U && (hw_bits & kThirdPartyEnabled) != 0U,
                    "Suspend must enable ignoreKBM and clear suspend mask only.");

            apply(plan_control_release(st, hw_bits, kMask));
            require(!hw_ignore && (hw_bits & kMask) == kMask && (hw_bits & kThirdPartyBit) == 0U,
                    "Release must restore suspended gameplay bits and ignoreKBM=false without touching third-party bits.");
        }

        // 2. Stale-race suspend when hw_ignore is already true must NEVER poison saved_ignore_km.
        {
            ControlSuspensionTracker st{};
            const auto a1 = plan_control_suspend(st, kMask, true, kMask, false);
            require(a1.set_ignore_kbm && a1.ignore_kbm_value, "Suspend must set ignoreKBM=true.");
            const auto a2 = plan_control_release(st, 0U, kMask);
            require(a2.set_ignore_kbm && !a2.ignore_kbm_value && (a2.bits_to_enable & kMask) == kMask,
                    "Release after pre-poisoned ignoreKBM must ALWAYS release ignoreKBM=false.");
        }

        // 3. FreeCam suspend (where Skyrim cleared movement/looking bits beforehand) still restores full mask.
        {
            ControlSuspensionTracker st{};
            constexpr std::uint32_t kPartiallyClearedByFreeCam = 0x0FC0U;
            const auto a1 = plan_control_suspend(st, kPartiallyClearedByFreeCam, false, kMask, true);
            require((a1.bits_to_disable & 0x003FU) == 0U, "Only remaining mask bits need disabling.");
            const auto a2 = plan_control_release(st, 0U, kMask);
            require((a2.bits_to_enable & kMask) == kMask,
                    "Release after FreeCam entry must restore ALL suspend mask bits.");
        }

        // 4. Watchdog heals late-stripped bits and stuck ignoreKBM only during unpaused gameplay without FreeCam.
        {
            ControlSuspensionTracker st{};
            (void)plan_control_suspend(st, kMask, false, kMask, false);
            (void)plan_control_release(st, 0U, kMask);

            const auto paused = plan_control_watchdog_heal(st, 0x0FF0U, true, false, false);
            require(!paused.watchdog_healed && paused.bits_to_enable == 0U,
                    "Watchdog must stay idle while paused or in menus.");

            const auto freecam = plan_control_watchdog_heal(st, 0x0FF0U, true, true, true);
            require(!freecam.watchdog_healed && freecam.bits_to_enable == 0U,
                    "Watchdog must stay idle while FreeCam is active.");

            const auto healed = plan_control_watchdog_heal(st, 0x0FF0U, true, true, false);
            require(healed.watchdog_healed && healed.set_ignore_kbm && !healed.ignore_kbm_value &&
                        healed.bits_to_enable == 0x000FU,
                    "Watchdog must heal stuck ignoreKBM and stripped gameplay bits in unpaused gameplay.");
        }

        // 5. Force reset clears saved tracker state and restores full suspend mask unconditionally.
        {
            ControlSuspensionTracker st{};
            (void)plan_control_suspend(st, 0U, true, kMask, true);
            const auto fr = plan_control_force_reset(st, 0x0F00U, kMask);
            require(fr.set_ignore_kbm && !fr.ignore_kbm_value && fr.bits_to_enable == 0x00FFU &&
                        !st.have_saved_controls && !st.have_saved_ignore_km,
                    "Force reset must clear tracker state, set ignoreKBM=false, and restore missing mask bits.");
        }
    }

    void phase4_special_cameras_and_pov_tests(const std::filesystem::path& directory)
    {
        // 1. Validate new anchors (player_pov, actor_b_pov) and motions (panorama_360, whip_pan).
        {
            CameraProfile custom;
            custom.id = "special-shots-test";
            custom.name = "Special Shots Test";
            custom.builtin = false;
            custom.rigs.push_back(CameraRig{"pov", "Player POV", "player_pov", Vector3{0.0F, 0.0F, 118.0F}, {}, 65.0F, "follow"});
            custom.rigs.push_back(CameraRig{"npc-pov", "NPC Eye-Line", "actor_b_pov", Vector3{0.0F, 18.0F, 118.0F}, {}, 55.0F, "fixed"});
            custom.rigs.push_back(CameraRig{"pano", "360 Pano", "player", Vector3{0.0F, 0.0F, 128.0F}, {0.0F, 22.5F, 0.0F}, 75.0F, "panorama_360"});
            custom.rigs.push_back(CameraRig{"whip", "Whip Pan", "scene_origin", Vector3{0.0F, -200.0F, 140.0F}, {}, 50.0F, "whip_pan"});
            validate_profile(custom);

            SceneFrame sf;
            sf.actor_count = 2U;
            sf.actors[0].id = 1ULL;
            sf.actors[0].position = Vector3{100.0F, 200.0F, 0.0F};
            sf.actors[0].orientation = skyrim_euler_to_quaternion(0.0F, 0.0F, 0.0F);
            sf.actors[1].id = 0x14ULL;
            sf.actors[1].position = Vector3{100.0F, 500.0F, 0.0F};
            sf.actors[1].orientation = skyrim_euler_to_quaternion(0.0F, 0.0F, 3.14159265F);

            // panorama_360 sweeps smoothly 0 -> pi -> 2*pi over 20s with direct_orientation + roll
            const SolvedCameraPose p0 = solve_camera_rig_pose(custom.rigs[2], &sf, Vector3{}, 0.0);
            const SolvedCameraPose p10 = solve_camera_rig_pose(custom.rigs[2], &sf, Vector3{}, 10.0);
            const SolvedCameraPose p20 = solve_camera_rig_pose(custom.rigs[2], &sf, Vector3{}, 20.0);
            require(p0.direct_orientation && p10.direct_orientation && p20.direct_orientation,
                    "panorama_360 must enable direct_orientation.");
            require(std::abs(p0.yaw_rad - 0.0F) < 0.05F &&
                        std::abs(p10.yaw_rad - 3.14159265F) < 0.05F &&
                        std::abs(p20.yaw_rad - 6.2831853F) < 0.05F,
                    "panorama_360 must sweep 0 -> 180 -> 360 deg continuously without seam flip.");
            constexpr float kDegToRad = 3.14159265358979323846F / 180.0F;
            require(std::abs(p0.roll_rad - 22.5F * kDegToRad) < 0.01F,
                    "CameraRig rotation_degrees.y must carry Dutch Roll into SolvedCameraPose.");

            // actor_b_pov positions camera forward (+18u toward -Y since actor_b faces pi) and aims back at actor_a
            const SolvedCameraPose npc_p = solve_camera_rig_pose(custom.rigs[1], &sf, Vector3{}, 0.0);
            require(npc_p.anchor_resolved && npc_p.position.y < sf.actors[1].position.y &&
                        npc_p.look_target.y < 250.0F,
                    "actor_b_pov must clear actor_b head mesh and aim toward Player.");
        }

        // 2. Easing curve checks (linear, smoothstep, ease_in_out, whip_snap, hold)
        {
            require(std::abs(apply_keyframe_easing(KeyframeEasing::linear, 0.25F) - 0.25F) < 1e-4F,
                    "linear easing must return u.");
            require(std::abs(apply_keyframe_easing(KeyframeEasing::hold, 0.99F) - 0.0F) < 1e-4F &&
                        std::abs(apply_keyframe_easing(KeyframeEasing::hold, 1.0F) - 1.0F) < 1e-4F,
                    "hold easing must step cleanly at u=1.");
            const float ss_25 = apply_keyframe_easing(KeyframeEasing::smoothstep, 0.25F);
            const float whip_25 = apply_keyframe_easing(KeyframeEasing::whip_snap, 0.25F);
            const float whip_50 = apply_keyframe_easing(KeyframeEasing::whip_snap, 0.50F);
            require(whip_25 < ss_25 && std::abs(whip_50 - 0.50F) < 1e-4F,
                    "whip_snap must accelerate steeply through mid-curve while crossing 0.5 cleanly.");
        }

        // 3. DevScenario parsing + evaluation of player_pov_free, roll_deg, easing=whip_snap, pov_snap
        {
            const auto pov_sc_path = directory / "pov_dragonsoul.json";
            {
                std::ofstream f(pov_sc_path, std::ios::binary);
                f << "{\n"
                  << "  \"name\": \"Dragon Soul Test\",\n"
                  << "  \"player_pov_free\": true,\n"
                  << "  \"initial_pov\": \"third_person\",\n"
                  << "  \"hide_game_hud_on_rec\": true,\n"
                  << "  \"sync_first_person_fov\": true,\n"
                  << "  \"pov_override_fov\": true,\n"
                  << "  \"keyframes\": [\n"
                  << "    {\"time_sec\": 0.0, \"roll_deg\": 0.0, \"easing\": \"linear\"},\n"
                  << "    {\"time_sec\": 5.0, \"roll_deg\": 18.0, \"easing\": \"whip_snap\", \"pov_snap\": \"first_person\"}\n"
                  << "  ]\n"
                  << "}\n";
            }
            const DevScenario ds = load_dev_scenario(pov_sc_path);
            require(ds.player_pov_free && ds.initial_pov == "third_person" &&
                        ds.hide_game_hud_on_rec && ds.pov_override_fov &&
                        ds.keyframes.size() == 2U &&
                        ds.keyframes[1].easing == KeyframeEasing::whip_snap &&
                        std::abs(ds.keyframes[1].roll_deg - 18.0F) < 0.01F &&
                        ds.keyframes[1].pov_snap == "first_person",
                    "Special POV/Roll/Whip DevScenario fields must parse accurately.");

            CameraRig base_rig{"wide", "Wide", "player", Vector3{0.0F, 0.0F, 120.0F}, {}, 65.0F, "follow"};
            CameraRig eval_rig = base_rig;
            LensSettings eval_lens{};
            int rig_idx = 0;
            std::string pov_snap;
            bool fast_damp = false;

            evaluate_dev_scenario_at(ds, 2.5, base_rig, eval_rig, eval_lens, rig_idx, &pov_snap, &fast_damp);
            require(fast_damp && pov_snap.empty() && std::abs(eval_rig.rotation_degrees.y - 9.0F) < 0.2F,
                    "At midpoint t=2.5s, whip_snap must flag fast_damping, keep roll=9 deg, and not trigger t=5s pov_snap early.");

            evaluate_dev_scenario_at(ds, 5.0, base_rig, eval_rig, eval_lens, rig_idx, &pov_snap, &fast_damp);
            require(pov_snap == "first_person" && std::abs(eval_rig.rotation_degrees.y - 18.0F) < 0.1F,
                    "At t=5.0s, pov_snap=first_person and roll=18 deg must fire cleanly.");

            const auto bad_roll = directory / "bad_roll.json";
            {
                std::ofstream f(bad_roll, std::ios::binary);
                f << "{\"keyframes\":[{\"time_sec\":0.0,\"roll_deg\":60.0}]}";
            }
            rejects([&]() { (void)load_dev_scenario(bad_roll); });

            const auto bad_ease = directory / "bad_ease.json";
            {
                std::ofstream f(bad_ease, std::ios::binary);
                f << "{\"keyframes\":[{\"time_sec\":0.0,\"easing\":\"elastic_bounce\"}]}";
            }
            rejects([&]() { (void)load_dev_scenario(bad_ease); });
        }
    }

    void phase3_shot_library_tests()
    {
        std::filesystem::path shots_dir;
        {
            std::filesystem::path probe = std::filesystem::current_path();
            for (int depth = 0; depth < 6; ++depth) {
                const auto candidate = probe / "profiles" / "shots";
                std::error_code ec;
                if (std::filesystem::is_directory(candidate, ec) && !ec) {
                    shots_dir = candidate;
                    break;
                }
                if (!probe.has_parent_path() || probe.parent_path() == probe) {
                    break;
                }
                probe = probe.parent_path();
            }
        }
        require(!shots_dir.empty(),
                "Could not locate repo profiles/shots directory for Shot Library tests.");

        const auto shots = load_shot_library(shots_dir);
        require(shots.size() >= 31U,
                "Expected at least 31 unified shot presets in profiles/shots/.");

        std::unordered_map<std::string, int> cat_counts;
        std::unordered_map<std::string, int> seen_ids;
        bool saw_dragon_soul = false;
        bool saw_panorama = false;
        bool saw_dutch = false;

        CameraRig baseline_rig;
        baseline_rig.id = "camera-1";
        baseline_rig.role = "Camera 1";
        baseline_rig.fov_degrees = 50.0F;
        baseline_rig.anchor = "player";
        baseline_rig.motion = "follow";

        for (const auto& s : shots) {
            require(!s.id.empty(), "Shot preset must have non-empty id.");
            require(seen_ids.find(s.id) == seen_ids.end(),
                    "Duplicate shot id found in Shot Library.");
            seen_ids[s.id] = 1;
            require(!s.name.empty(), "Shot preset must have non-empty name.");
            require(!s.description.empty(), "Shot preset must have non-empty description.");
            require(!s.export_filename.empty(), "Shot preset must have export_filename.");
            require(!s.lower_third_text.empty(), "Shot preset must have lower_third_text.");
            require(s.initial_roll_deg >= -45.0F && s.initial_roll_deg <= 45.0F,
                    "Shot preset initial_roll_deg out of [-45, 45] range.");

            cat_counts[s.category] += 1;

            CameraRig eval_rig = baseline_rig;
            LensSettings eval_lens{};
            eval_lens.focus_distance = s.initial_focus_distance;
            eval_lens.f_stop = s.initial_f_stop;
            int rig_idx = s.selected_rig;
            for (const double t : {0.0, 4.0, 12.0}) {
                std::string pov_snap;
                bool fast_damp = false;
                evaluate_dev_scenario_at(
                    s, t, baseline_rig, eval_rig, eval_lens, rig_idx,
                    &pov_snap, &fast_damp);
                require(std::isfinite(eval_rig.offset.x) &&
                            std::isfinite(eval_rig.offset.y) &&
                            std::isfinite(eval_rig.offset.z),
                        "Shot keyframe evaluation produced non-finite rig offset.");
                require(std::isfinite(eval_rig.fov_degrees) &&
                            std::isfinite(eval_lens.focus_distance) &&
                            std::isfinite(eval_lens.f_stop),
                        "Shot keyframe evaluation produced non-finite optics.");
            }

            if (s.id == "special_01_dragon_soul_live_pov") {
                saw_dragon_soul = true;
                require(s.player_pov_free && s.hide_game_hud_on_rec && !s.pov_override_fov,
                        "Dragon Soul Live POV must keep player_pov_free + hide_game_hud_on_rec + native FOV.");
            } else if (s.id == "special_09_panorama_360_center") {
                saw_panorama = true;
                require(s.rig_motion == "panorama_360",
                        "360 panorama shot must use panorama_360 rig motion.");
            } else if (s.id == "special_07_dutch_angle_tension") {
                saw_dutch = true;
                require(s.initial_roll_deg >= 15.0F,
                        "Dutch Angle shot must specify canted initial_roll_deg >= 15.");
            }
        }

        require(cat_counts["scale"] >= 8, "Expected >= 8 Shot Scale presets.");
        require(cat_counts["moves"] >= 7, "Expected >= 7 Camera Moves presets.");
        require(cat_counts["lens"] >= 4, "Expected >= 4 Lens & Optical presets.");
        require(cat_counts["special"] >= 9, "Expected >= 9 Player POV & Special presets.");
        require(cat_counts["multicam"] >= 3, "Expected >= 3 Multi-Cam presets.");
        require(saw_dragon_soul && saw_panorama && saw_dutch,
                "Expected signature Dragon Soul, 360 Panorama, and Dutch Angle shots.");
    }

    void phase4_keyframe_persistence_tests(const std::filesystem::path& directory)
    {
        require(sanitize_shot_id("My Hero Shot! ../01") == "my_hero_shot_01",
                "sanitize_shot_id must sanitize mixed case and punctuation cleanly.");
        require(sanitize_shot_id("...") == "custom_shot",
                "sanitize_shot_id must fall back cleanly when empty.");

        const auto shots_dir = directory / "custom_shots";
        std::filesystem::create_directories(shots_dir);

        DevScenario orig;
        orig.id = "custom_dragon_combo";
        orig.category = "special";
        orig.name = "Custom Dragon Combo";
        orig.description = "Authored in Keyframe Studio";
        orig.autoload_save = "most_recent";
        orig.profile_id = "exploration";
        orig.selected_rig = 0;
        orig.rig_anchor = "player";
        orig.rig_motion = "follow";
        orig.has_initial_offset = true;
        orig.initial_offset = Vector3{10.0F, -220.0F, 145.0F};
        orig.has_initial_rotation = true;
        orig.initial_rotation_deg = Vector3{-4.0F, 18.0F, 12.0F};
        orig.initial_roll_deg = 18.0F;
        orig.player_pov_free = true;
        orig.hide_game_hud_on_rec = true;
        orig.initial_focal_length_mm = 35.0F;
        orig.initial_focus_distance = 190.0F;
        orig.initial_f_stop = 2.8F;
        orig.take_label = "Custom_Take";
        orig.export_filename = "custom_dragon_combo.mp4";
        orig.lower_third_text = "DRAGON COMBO";
        orig.lower_third_subtitle = "35MM -> 85MM WHIP SNAP";
        orig.lower_third_position = 2;
        orig.lower_third_accent_theme = 1;

        DevScenarioKeyframe k0;
        k0.time_sec = 0.0;
        k0.focal_length_mm = 35.0F;
        k0.focus_distance = 190.0F;
        k0.f_stop = 2.8F;
        k0.roll_deg = 18.0F;
        k0.easing = KeyframeEasing::smoothstep;

        DevScenarioKeyframe k1;
        k1.time_sec = 4.0;
        k1.offset_delta = Vector3{40.0F, 95.0F, -18.0F};
        k1.rotation_delta_deg = Vector3{3.0F, 0.0F, 22.0F};
        k1.focal_length_mm = 85.0F;
        k1.focus_distance = 140.0F;
        k1.f_stop = 1.8F;
        k1.roll_deg = 24.0F;
        k1.easing = KeyframeEasing::whip_snap;

        DevScenarioKeyframe k2;
        k2.time_sec = 8.0;
        k2.focal_length_mm = 50.0F;
        k2.focus_distance = 220.0F;
        k2.f_stop = 4.0F;
        k2.easing = KeyframeEasing::hold;
        k2.pov_snap = "first_person";

        // Intentionally insert out-of-order to verify save_dev_scenario sorts cleanly.
        orig.keyframes = {k2, k0, k1};

        const auto saved_path = shots_dir / "custom_dragon_combo.json";
        save_dev_scenario(orig, saved_path);
        const DevScenario loaded = load_dev_scenario(saved_path);
        require(loaded.id == orig.id && loaded.name == orig.name,
                "Loaded shot id/name must round-trip cleanly.");
        require(loaded.has_initial_offset && std::abs(loaded.initial_offset.y - (-220.0F)) < 0.01F,
                "Loaded shot initial_offset must round-trip.");
        require(loaded.has_initial_rotation && std::abs(loaded.initial_roll_deg - 18.0F) < 0.01F,
                "Loaded shot initial_roll_deg must round-trip.");
        require(loaded.player_pov_free && loaded.hide_game_hud_on_rec,
                "Loaded shot POV flags must round-trip.");
        require(loaded.keyframes.size() == 3U &&
                    loaded.keyframes[0].time_sec == 0.0 &&
                    loaded.keyframes[1].easing == KeyframeEasing::whip_snap &&
                    std::abs(loaded.keyframes[1].roll_deg - 24.0F) < 0.01F &&
                    loaded.keyframes[2].pov_snap == "first_person",
                "Loaded keyframes must be sorted and match easing/roll/pov_snap.");

        const auto lib = load_shot_library(shots_dir);
        require(lib.size() == 1U && lib[0].id == "custom_dragon_combo",
                "load_shot_library must discover newly saved custom shot JSON.");
    }

    void phase6_vr_simulcam_tests()
    {
        VrSimulCamEngine vr;
        VrSimulCamConfig cfg;
        cfg.position_smoothing_hz = 10.0F;
        cfg.rotation_smoothing_hz = 10.0F;
        cfg.horizon_level_strength = 1.0F;
        cfg.intentional_roll_deg = 0.0F;
        vr.set_config(cfg);

        // 1. Initial sample snaps cleanly + Gyro Horizon Leveling cancels accidental 25-deg wrist roll.
        constexpr double kPi = 3.14159265358979323846;
        const float deg2rad = static_cast<float>(kPi / 180.0);
        VrControllerPose r_hand;
        r_hand.valid = true;
        r_hand.position = Vector3{100.0F, 200.0F, 120.0F};
        r_hand.orientation = euler_xyz_to_quaternion(5.0F * deg2rad, 25.0F * deg2rad, 45.0F * deg2rad);

        VrControllerPose l_hand;
        l_hand.valid = true;

        const auto out1 = vr.step(r_hand, l_hand, 1.0 / 90.0, 9.5);
        require(out1.comfort_budget_ok && std::abs(out1.roll_deg) < 0.05F,
                "Gyro horizon leveling with strength=1.0 must eliminate accidental wrist roll.");
        require(std::abs(out1.pitch_deg - 5.0F) < 0.25F && std::abs(out1.yaw_deg - 45.0F) < 0.25F,
                "Gyro horizon leveling must preserve pitch and yaw while canceling roll.");

        // 2. Intentional Dutch roll + exponential jitter smoothing.
        cfg.intentional_roll_deg = 15.0F;
        vr.set_config(cfg);
        r_hand.position = Vector3{110.0F, 200.0F, 120.0F}; // +10u jump
        const auto out2 = vr.step(r_hand, l_hand, 0.0111, 14.5);
        require(!out2.comfort_budget_ok,
                "Frame time 14.5ms (> 11.11ms) must flag comfort_budget_ok=false for 90 Hz VR safety.");
        require(out2.position.x > 100.0F && out2.position.x < 103.0F,
                "Exponential smoothing must damp sudden handheld step jumps instead of snapping.");
        require(std::abs(out2.roll_deg - 15.0F) < 0.25F,
                "Intentional Dutch roll target (15 deg) must hold cleanly.");

        // 3. Left-hand thumbstick focal length zoom & grip+stick focus pull.
        l_hand.stick_y = 1.0F;
        l_hand.grip = 0.8F;
        l_hand.stick_x = 1.0F;
        const auto out3 = vr.step(r_hand, l_hand, 0.20, 9.0);
        require(out3.focal_length_mm > 36.0F && out3.focus_distance > 225.0F,
                "Left thumbstick + grip must drive optical focal length and focus distance cleanly.");

        // 4. Virtual Tripod drop locks pose & exports valid CameraRig.
        require(vr.drop_tripod(0, "Hearth Low"), "drop_tripod(0) must succeed.");
        r_hand.position = Vector3{500.0F, -300.0F, 240.0F};
        const auto out4 = vr.step(r_hand, l_hand, 0.05, 8.5);
        require(out4.tripod_locked && std::abs(out4.position.x - out3.position.x) < 1.5F,
                "Locked tripod slot must ignore subsequent hand movement.");

        const CameraRig exported = vr.export_slot_as_camera_rig(0, Vector3{100.0F, 200.0F, 0.0F});
        require(exported.anchor == "scene_origin" && exported.role == "Hearth Low" &&
                    std::isfinite(exported.offset.x) && exported.fov_degrees > 10.0F,
                "Exported VR tripod CameraRig must be valid and interoperable with CameraProfile.");

        // 5. Left-wrist Director Slate raycast intersection & late-bound OpenVR probe.
        float u = -1.0F;
        float v = -1.0F;
        const bool hit = VrSimulCamEngine::raycast_wrist_slate(
            Vector3{0.0F, 0.0F, 1.0F}, Vector3{0.0F, 0.0F, -1.0F},
            Vector3{0.0F, 0.0F, 0.0F}, Quaternion{1.0F, 0.0F, 0.0F, 0.0F},
            0.28F, 0.18F, u, v);
        require(hit && std::abs(u - 0.5F) < 1e-4F && std::abs(v - 0.5F) < 1e-4F,
                "Direct perpendicular ray must hit center (u=0.5, v=0.5) of wrist slate.");
        const bool miss_edge = VrSimulCamEngine::raycast_wrist_slate(
            Vector3{0.40F, 0.0F, 1.0F}, Vector3{0.0F, 0.0F, -1.0F},
            Vector3{0.0F, 0.0F, 0.0F}, Quaternion{1.0F, 0.0F, 0.0F, 0.0F},
            0.28F, 0.18F, u, v);
        require(!miss_edge, "Ray outside quad bounds must miss.");
        const bool miss_back = VrSimulCamEngine::raycast_wrist_slate(
            Vector3{0.0F, 0.0F, 1.0F}, Vector3{0.0F, 0.0F, 1.0F},
            Vector3{0.0F, 0.0F, 0.0F}, Quaternion{1.0F, 0.0F, 0.0F, 0.0F},
            0.28F, 0.18F, u, v);
        require(!miss_back, "Ray pointing away from wrist slate must miss.");
        require(!VrSimulCamEngine::is_openvr_module_loaded(),
                "openvr_api.dll must not be statically linked into offline director tests.");
    }

    void ui_workspace_and_theme_persistence_tests(const std::filesystem::path& directory)
    {
        DirectorSettings def_s;
        require(def_s.ui_theme == 0 && !def_s.workspace.has_saved_layout,
                "Default settings must use Cinema Dark Studio theme (0) with no saved workspace yet.");

        DirectorSettings s;
        s.ui_theme = 5; // Sovngarde Sky-Map
        s.workspace.has_saved_layout = true;
        s.workspace.main_x = 120.0F;
        s.workspace.main_y = 64.0F;
        s.workspace.main_w = 1320.0F;
        s.workspace.main_h = 880.0F;
        s.workspace.record_compact_w = 690.0F;
        s.workspace.record_show_takes_pane = false;
        s.workspace.show_record_live_monitor = true;
        s.workspace.record_monitor_height = 245.0F;
        s.workspace.popout_nle_monitor = true;
        s.workspace.popout_nle_x = 40.0F;
        s.workspace.popout_nle_y = 80.0F;
        s.workspace.popout_nle_w = 720.0F;
        s.workspace.popout_nle_h = 500.0F;
        s.workspace.popout_record_monitor = true;
        s.workspace.popout_rec_x = 900.0F;
        s.workspace.popout_rec_y = 140.0F;
        s.workspace.popout_rec_w = 540.0F;
        s.workspace.popout_rec_h = 380.0F;
        s.workspace.show_viewfinder = false;
        s.workspace.viewfinder_x = 30.0F;
        s.workspace.viewfinder_y = 50.0F;
        s.workspace.viewfinder_w = 420.0F;
        s.workspace.viewfinder_h = 360.0F;

        const auto ini = directory / "workspace_theme_test.ini";
        save_director_settings(s, ini);
        const DirectorSettings loaded = load_director_settings(ini);
        require(loaded.ui_theme == 5, "Loaded ui_theme must match saved theme index.");
        require(loaded.workspace.has_saved_layout &&
                    std::abs(loaded.workspace.main_x - 120.0F) < 0.01F &&
                    std::abs(loaded.workspace.main_w - 1320.0F) < 0.01F &&
                    std::abs(loaded.workspace.record_compact_w - 690.0F) < 0.01F &&
                    !loaded.workspace.record_show_takes_pane &&
                    loaded.workspace.popout_nle_monitor &&
                    std::abs(loaded.workspace.popout_nle_w - 720.0F) < 0.01F &&
                    loaded.workspace.popout_record_monitor &&
                    !loaded.workspace.show_viewfinder &&
                    std::abs(loaded.workspace.viewfinder_w - 420.0F) < 0.01F,
                "Saved Premiere/Avid-style WorkspaceLayoutConfig must round-trip cleanly through INI.");
    }

    void project_and_workflow_settings_tests(const std::filesystem::path& directory)
    {
        ProjectConfig pc{};
        record_recent_project(pc, "");
        record_recent_project(pc, "   \r\n ");
        require(pc.recent_projects.empty(), "Empty or blank recent paths must be ignored.");

        for (int i = 1; i <= 7; ++i) {
            record_recent_project(pc, "C:\\Films\\Proj" + std::to_string(i) + "\\proj.scproj.json");
        }
        require(pc.recent_projects.size() == 6U &&
                    pc.recent_projects.front() == "C:\\Films\\Proj7\\proj.scproj.json" &&
                    pc.recent_projects.back() == "C:\\Films\\Proj2\\proj.scproj.json",
                "record_recent_project must cap recent projects at 6 newest entries.");

        // Case-insensitive dedup + promote to index 0
        record_recent_project(pc, "c:\\films\\proj3\\proj.scproj.json");
        require(pc.recent_projects.size() == 6U &&
                    pc.recent_projects.front() == "c:\\films\\proj3\\proj.scproj.json",
                "record_recent_project must deduplicate case-insensitively and promote to front.");

        DirectorSettings s{};
        s.project_config.project_name = "Dragonreach Epilogue";
        s.project_config.director_name = "Kirk LaSalle";
        s.project_config.scene_slate = "Scene 04 / Shot B";
        s.project_config.notes = "Clear weather, 50mm prime.";
        s.project_config.project_file = "D:\\Skyrim\\Projects\\dragonreach\\Projects\\dragonreach.scproj.json";
        s.project_config.recent_projects = pc.recent_projects;

        s.workflow_config.auto_queue_recorded_take = true;
        s.workflow_config.auto_open_edit_after_rec = true;
        s.workflow_config.default_hide_hud_on_rec = true;
        s.workflow_config.auto_save_project_on_export = false;
        s.workflow_config.default_still_duration_sec = 7.5F;
        s.workflow_config.default_transition_sec = 1.25F;
        s.workflow_config.default_timeline_snap = false;
        s.workflow_config.default_monitor_audio = false;
        s.workflow_config.mute_game_music = true;
        s.workflow_config.mute_game_voice = true;

        const auto ini = directory / "project_workflow_test.ini";
        save_director_settings(s, ini);
        const DirectorSettings loaded = load_director_settings(ini);
        require(loaded.project_config.project_name == "Dragonreach Epilogue" &&
                    loaded.project_config.director_name == "Kirk LaSalle" &&
                    loaded.project_config.scene_slate == "Scene 04 / Shot B" &&
                    loaded.project_config.notes == "Clear weather, 50mm prime." &&
                    loaded.project_config.project_file == s.project_config.project_file &&
                    loaded.project_config.recent_projects.size() == 6U &&
                    loaded.project_config.recent_projects[0] == pc.recent_projects[0],
                "Saved [Project] metadata and 6 recent projects must round-trip cleanly.");
        require(loaded.workflow_config.auto_queue_recorded_take &&
                    loaded.workflow_config.auto_open_edit_after_rec &&
                    loaded.workflow_config.default_hide_hud_on_rec &&
                    !loaded.workflow_config.auto_save_project_on_export &&
                    std::abs(loaded.workflow_config.default_still_duration_sec - 7.5F) < 0.01F &&
                    std::abs(loaded.workflow_config.default_transition_sec - 1.25F) < 0.01F &&
                    !loaded.workflow_config.default_timeline_snap &&
                    !loaded.workflow_config.default_monitor_audio &&
                    loaded.workflow_config.mute_game_music &&
                    loaded.workflow_config.mute_game_voice,
                "Saved [Workflow] automation, editorial defaults, and Game Music/Voice mute flags must round-trip cleanly.");

        // Out-of-range float clamping on load
        const auto clamp_ini = directory / "project_workflow_clamp.ini";
        {
            std::ofstream f(clamp_ini, std::ios::binary);
            f << "[Workflow]\r\n"
              << "DefaultStillDurationSec=99.0\r\n"
              << "DefaultTransitionSec=0.01\r\n";
        }
        const DirectorSettings clamped = load_director_settings(clamp_ini);
        require(std::abs(clamped.workflow_config.default_still_duration_sec - 15.0F) < 0.01F &&
                    std::abs(clamped.workflow_config.default_transition_sec - 0.10F) < 0.01F,
                "Out-of-range Workflow float settings must clamp safely on load.");
    }

    void ui_pass3_export_audio_and_workspace_slots_tests(const std::filesystem::path& directory)
    {
        // 1. Project -> Export filename builder
        {
            ProjectConfig p{};
            p.project_name = "Whiterun Battle: Cut #2!";
            p.scene_slate = "Scene 03 / Hero";
            require(build_project_export_filename(p, ExportFormat::mp4_h264_mf) ==
                        "Whiterun_Battle_Cut_2_Scene_03_Hero.mp4",
                    "MP4 project export filename must sanitize and combine Project + Slate.");
            require(build_project_export_filename(p, ExportFormat::png_sequence) ==
                        "Whiterun_Battle_Cut_2_Scene_03_Hero",
                    "PNG sequence export name must omit .mp4 extension.");

            p.scene_slate.clear();
            require(build_project_export_filename(p, ExportFormat::mp4_h264_mf) ==
                        "Whiterun_Battle_Cut_2.mp4",
                    "Empty scene slate must omit trailing underscore.");

            p.project_name.clear();
            require(build_project_export_filename(p, ExportFormat::mp4_h264_mf) ==
                        "SkyrimCinemaExport.mp4",
                    "Empty project name + slate must fall back to SkyrimCinemaExport.mp4.");
        }

        // 2. Named Workspace Slots & Export Audio Finishing INI round-trip + clamping
        {
            DirectorSettings s{};
            s.export_config.output_filename = "CustomMaster_01.mp4";
            s.export_config.auto_sync_from_project = false;
            s.export_config.master_audio_gain = 1.45F;
            s.export_config.audio_normalize_peak = true;

            s.workspace_slots[0].name = "Director Blocking";
            s.workspace_slots[0].layout.has_saved_layout = true;
            s.workspace_slots[0].layout.record_show_takes_pane = false;
            s.workspace_slots[0].layout.record_compact_w = 690.0F;

            s.workspace_slots[1].name = "Color & Edit";
            s.workspace_slots[1].layout.has_saved_layout = true;
            s.workspace_slots[1].layout.main_w = 1440.0F;
            s.workspace_slots[1].layout.popout_nle_monitor = true;

            const auto ini = directory / "pass3_slots_audio.ini";
            save_director_settings(s, ini);
            const DirectorSettings loaded = load_director_settings(ini);
            require(loaded.export_config.output_filename == "CustomMaster_01.mp4" &&
                        !loaded.export_config.auto_sync_from_project &&
                        std::abs(loaded.export_config.master_audio_gain - 1.45F) < 0.01F &&
                        loaded.export_config.audio_normalize_peak,
                    "Export OutputFilename, AutoSync, MasterAudioGain, and Normalize must round-trip.");
            require(loaded.workspace_slots[0].name == "Director Blocking" &&
                        loaded.workspace_slots[0].layout.has_saved_layout &&
                        !loaded.workspace_slots[0].layout.record_show_takes_pane &&
                        std::abs(loaded.workspace_slots[0].layout.record_compact_w - 690.0F) < 0.01F &&
                        loaded.workspace_slots[1].name == "Color & Edit" &&
                        loaded.workspace_slots[1].layout.has_saved_layout &&
                        std::abs(loaded.workspace_slots[1].layout.main_w - 1440.0F) < 0.01F &&
                        loaded.workspace_slots[1].layout.popout_nle_monitor &&
                        !loaded.workspace_slots[2].layout.has_saved_layout,
                    "Named Workspace Slots 0..2 must round-trip independently through INI.");

            const auto clamp_ini = directory / "pass3_audio_clamp.ini";
            {
                std::ofstream f(clamp_ini, std::ios::binary);
                f << "[Export]\r\nMasterAudioGain=9.5\r\n";
            }
            const DirectorSettings clamped = load_director_settings(clamp_ini);
            require(std::abs(clamped.export_config.master_audio_gain - 2.0F) < 0.01F,
                    "MasterAudioGain must clamp safely to [0.0, 2.0].");
        }

        // 3. VideoExporter single-pass float mix + -1.0 dBFS peak normalization verification
        {
            const auto norm_dir = directory / "audio_norm_export";
            std::filesystem::create_directories(norm_dir);
            const auto quiet_src = norm_dir / "quiet_src.mp4";
            {
                VideoRecorder rec;
                VideoRecorderConfig rcfg;
                rcfg.target_width = 320;
                rcfg.target_height = 240;
                rcfg.fps = 30;
                rcfg.bitrate_bps = 1'200'000U;
                rcfg.enable_audio = true;
                require(rec.start(quiet_src, rcfg), "Quiet source MP4 must start.");

                std::vector<std::uint8_t> bgra(320ULL * 240ULL * 4ULL, 180U);
                for (int f = 0; f < 45; ++f) {
                    const std::int64_t pts_us = static_cast<std::int64_t>(f) * 33'333;
                    require(rec.push_cpu_frame(bgra.data(), 320, 240, 320 * 4, false, pts_us),
                            "Quiet video frame push must succeed.");
                    std::vector<std::int16_t> pcm(1600ULL * 2ULL, 0);
                    for (std::size_t s = 0; s < 1600ULL; ++s) {
                        const double t = static_cast<double>(f * 1600 + static_cast<int>(s)) / 48000.0;
                        const std::int16_t sample = static_cast<std::int16_t>(
                            std::lround(std::sin(2.0 * 3.14159265 * 440.0 * t) * 0.12 * 32767.0));
                        pcm[s * 2ULL + 0] = sample;
                        pcm[s * 2ULL + 1] = sample;
                    }
                    require(rec.push_audio_pcm(pcm.data(), 1600ULL, false),
                            "Quiet audio frame push must succeed.");
                }
                std::uint64_t bytes = 0;
                require(rec.stop(&bytes) && bytes > 0, "Quiet source MP4 must finalize.");
            }

            EditSequence seq;
            EditClip clip{};
            clip.id = "cut-norm";
            clip.take_id = "quiet-take";
            clip.take_duration = Timestamp{std::chrono::milliseconds{1500}};
            clip.source_in = Timestamp::zero();
            clip.source_out = Timestamp{std::chrono::milliseconds{1500}};
            clip.camera_id = "wide";
            seq.append(clip);
            std::unordered_map<std::string, std::filesystem::path> map{{"quiet-take", quiet_src}};

            auto run_export = [&](const std::filesystem::path& out_p, bool normalize, float gain) {
                VideoExporter exp;
                ExportConfig ecfg{};
                ecfg.format = ExportFormat::mp4_h264_mf;
                ecfg.preset = QualityPreset::fast_preview;
                ecfg.width = 320;
                ecfg.height = 240;
                ecfg.fps = 30;
                ecfg.include_game_audio = true;
                ecfg.master_audio_gain = gain;
                ecfg.audio_normalize_peak = normalize;
                ecfg.master_fade_in_sec = 0.2F;
                ecfg.master_fade_out_sec = 0.2F;
                require(exp.start_export(seq, map, ecfg, out_p), "Audio finishing export must start.");
                for (int wait_i = 0; wait_i < 200; ++wait_i) {
                    const ExportProgress p = exp.progress();
                    if (!p.running && p.finished) {
                        require(p.succeeded, ("Audio finishing export failed: " + p.message).c_str());
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
                require(exp.progress().succeeded, "Audio finishing export must finish cleanly.");
            };

            const auto out_raw = norm_dir / "out_raw.mp4";
            const auto out_norm = norm_dir / "out_norm.mp4";
            run_export(out_raw, false, 1.0F);
            run_export(out_norm, true, 1.0F);

            const auto peaks_raw = extract_mp4_waveform_peaks(out_raw, 16);
            const auto peaks_norm = extract_mp4_waveform_peaks(out_norm, 16);
            float max_raw = 0.0F;
            float max_norm = 0.0F;
            for (const float v : peaks_raw) {
                max_raw = std::max(max_raw, v);
            }
            for (const float v : peaks_norm) {
                max_norm = std::max(max_norm, v);
            }
            require(max_raw > 0.02F && max_norm > max_raw * 2.5F && max_norm <= 1.0F,
                    "Peak normalization (-1 dBFS) must substantially boost quiet audio without clipping.");
        }
    }
}

int main()
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("skyrim-cinema-director-tests-" + std::to_string(GetCurrentProcessId()));
    bool owns_directory{};
    try {
        owns_directory = std::filesystem::create_directory(directory);
        require(owns_directory, "Test directory must be unique.");
        profiles(directory);
        std::cout << "PASS: built-ins, custom edits, persistence, validation, snapshots and write errors\n";
        preflight_and_clock();
        std::cout << "PASS: preflight failures, timed/rolling clocks and finalization boundaries\n";
        edit_sequence();
        std::cout << "PASS: non-destructive trims, reorder, cut boundaries and source-time mapping\n";
        jkl_and_hotkey_config(directory);
        std::cout << "PASS: J/K/L shuttle transport, hotkey parsing, and INI settings persistence\n";
        storage_budget_and_scc_console(directory);
        std::cout << "PASS: storage budget monitoring and 28-command scc console dispatcher\n";
        advanced_nle_and_key_conflicts(directory);
        std::cout << "PASS: NLE transitions, split/duplicate, project JSON, and key-conflict engine\n";
        media_foundation_nle_roundtrip(directory);
        std::cout << "PASS: Media Foundation H.264 MP4 encode, scrubbed decode, and MP4/PNG sequence export\n";
        audio_aac_and_export_protection_roundtrip(directory);
        std::cout << "PASS: AAC 48kHz audio muxing, waveform extraction, mixed audio export, and unique filenames\n";
        track_b_live_audio_playback_tests(directory);
        std::cout << "PASS: Live WASAPI NLE audio mix curves, speed scaling, invalidation, and clean shutdown\n";
        track_c_screplay_v2_and_multicam_tests(directory);
        std::cout << "PASS: .screplay v2 binary persistence, CameraRigSolver, and multi-camera NLE export\n";
        track_d_creator_finishing_tests(directory);
        std::cout << "PASS: ExportConfig finishing INI, lower-third title burn-in, master fades, and 16:10 export\n";
        phase2_camera_operator_tests();
        std::cout << "PASS: Phase 2 Camera Operator rig movement, focus/stop pulls, 3rd-person orbit, projection, and 3D prop\n";
        phase3_lockoff_and_still_media_tests(directory);
        std::cout << "PASS: Phase 3 Camera Lock-Off, 1-4 rig validation, WIC PNG stills, and still timeline export\n";
        dev_scenario_tests(directory);
        std::cout << "PASS: Programmatic DEV Scenario Runner JSON validation, safety bounds, and smoothstep keyframing\n";
        resource_governor_tests();
        std::cout << "PASS: Precision Resource Governor hysteresis, Present percentiles, stress CSV, and subsystem clamps\n";
        input_control_recovery_tests();
        std::cout << "PASS: ControlMap suspend/release, FreeCam guard, post-release watchdog, and force reset\n";
        phase4_special_cameras_and_pov_tests(directory);
        std::cout << "PASS: Special cameras (player_pov, actor_b_pov, panorama_360, Dutch roll, whip_snap easing, one-shot POV snap)\n";
        phase3_shot_library_tests();
        std::cout << "PASS: Unified 31-shot Cinematic Shot Library validation across all 5 categories\n";
        phase4_keyframe_persistence_tests(directory);
        std::cout << "PASS: Phase 4 Keyframe Choreography atomic save & Shot Library reload round-trip\n";
        phase6_vr_simulcam_tests();
        std::cout << "PASS: Phase 6 Skyrim VR Handheld SimulCam smoothing, horizon level, tripod lock, and wrist-slate raycast\n";
        ui_workspace_and_theme_persistence_tests(directory);
        std::cout << "PASS: UI theme selector (0..5) and NLE Workspace layout INI persistence\n";
        project_and_workflow_settings_tests(directory);
        std::cout << "PASS: Professional Project management, recent projects LRU, and Workflow INI persistence\n";
        ui_pass3_export_audio_and_workspace_slots_tests(directory);
        std::cout << "PASS: Project-synced Export filename, Named Workspace Slots (0..2), and Master Gain / Peak Normalize\n";
        if (owns_directory) {
            std::error_code ec;
            std::filesystem::remove_all(directory, ec);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        // This is a unique, test-created directory, never a workspace or game directory.
        if (owns_directory) {
            std::error_code ec;
            std::filesystem::remove_all(directory, ec);
        }
        return 1;
    }
}
