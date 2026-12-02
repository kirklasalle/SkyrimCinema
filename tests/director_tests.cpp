#include "skyrim_cinema/preflight.h"
#include "skyrim_cinema/audio_playback.h"
#include "skyrim_cinema/camera_operator.h"
#include "skyrim_cinema/camera_rig_solver.h"
#include "skyrim_cinema/edit_sequence.h"
#include "skyrim_cinema/hotkey_config.h"
#include "skyrim_cinema/jkl_transport.h"
#include "skyrim_cinema/key_conflicts.h"
#include "skyrim_cinema/replay_file.h"
#include "skyrim_cinema/scc_console.h"
#include "skyrim_cinema/storage_budget.h"
#include "skyrim_cinema/video_compositor.h"
#include "skyrim_cinema/video_exporter.h"
#include "skyrim_cinema/video_player.h"
#include "skyrim_cinema/video_recorder.h"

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
                << "[Export]\r\nMasterFadeInSec=nan\r\nMasterFadeOutSec=inf\r\nTitleDurationSec=nan\r\n";
        }
        const auto safe_nan = load_director_settings(nan_ini);
        require(std::isfinite(safe_nan.panel_opacity) &&
                std::isfinite(safe_nan.storage_config.max_storage_gb) &&
                std::isfinite(safe_nan.storage_config.min_free_disk_gb) &&
                std::isfinite(safe_nan.export_config.master_fade_in_sec) &&
                std::isfinite(safe_nan.export_config.master_fade_out_sec) &&
                std::isfinite(safe_nan.export_config.title_duration_sec),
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
        s.export_config.title_duration_sec = 4.5F;
        s.export_config.title_position = 1;
        save_director_settings(s, ini_path);

        const DirectorSettings loaded = load_director_settings(ini_path);
        require(loaded.export_config.width == 1920 && loaded.export_config.height == 1200 &&
                std::abs(loaded.export_config.master_fade_in_sec - 0.75F) < 0.02F &&
                std::abs(loaded.export_config.master_fade_out_sec - 1.25F) < 0.02F &&
                loaded.export_config.title_text == "WHITERUN GATE - SCENE 1" &&
                std::abs(loaded.export_config.title_duration_sec - 4.5F) < 0.05F &&
                loaded.export_config.title_position == 1,
                "Track D ExportConfig finishing fields must roundtrip cleanly through INI.");

        // 2. Bitmap title overlay pixel validation across all 3 positions.
        for (int pos = 0; pos <= 2; ++pos) {
            RgbaFrame slate;
            render_slate_rgba_frame(640, 480, 0x203040U, 0.0, slate);
            const RgbaFrame before = slate;
            burn_title_overlay_rgba(slate, "SKYRIM TEST", pos, 1.0F);
            int changed_px = 0;
            for (std::size_t idx = 0; idx < slate.pixels.size(); idx += 4ULL) {
                if (slate.pixels[idx] != before.pixels[idx] ||
                    slate.pixels[idx + 1] != before.pixels[idx + 1] ||
                    slate.pixels[idx + 2] != before.pixels[idx + 2]) {
                    ++changed_px;
                }
            }
            require(changed_px > 400, "Title overlay must render pill and glyphs into RGBA frame.");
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
