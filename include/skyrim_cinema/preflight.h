#pragma once

#include "skyrim_cinema/camera_profiles.h"

#include <cstdint>
#include <string>
#include <vector>

namespace skyrim_cinema
{
    enum class RecordingMode { timed, rolling };
    enum class CaptureState { idle, recording, pending_finalization, interrupted_partial, failed_finalization };

    struct PreflightConditions
    {
        bool runtime_supported{};
        bool dependencies_ready{};
        bool capture_adapter_ready{};
        bool gameplay_active{};
        bool operation_in_progress{};
        bool anchors_resolved{};
        bool locations_supported{};
        bool storage_writable{};
        bool storage_budget_available{};
        bool buffer_ready{};
        bool camera_motion_supported{};
        bool limitations_acknowledged{};
        std::vector<ActorId> actors;
    };

    class CaptureClock;

    struct PreflightReport
    {
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        std::uint64_t estimated_storage_bytes{};
        std::string recording_scope;

        [[nodiscard]] bool ready() const { return verified_ && errors.empty(); }

    private:
        friend PreflightReport run_preflight(const CameraProfile& profile, const PreflightConditions& conditions);
        friend class CaptureClock;

        bool verified_{false};
        std::uint64_t token_{0};
    };

    [[nodiscard]] PreflightReport run_preflight(
        const CameraProfile& profile, const PreflightConditions& conditions);

    // A clock can start only from a verified, unconsumed preflight report.
    class CaptureClock
    {
    public:
        void start(const PreflightReport& report, RecordingMode mode);
        void advance(Timestamp active_elapsed);
        void stop();
        void interrupt_partial();
        void acknowledge_finalized();
        void fail_finalization();
        void reset_after_failure();

        [[nodiscard]] CaptureState state() const { return state_; }
        [[nodiscard]] bool recording() const { return state_ == CaptureState::recording; }
        [[nodiscard]] Timestamp elapsed() const { return elapsed_; }
        [[nodiscard]] bool take_pending() const
        {
            return state_ == CaptureState::pending_finalization ||
                   state_ == CaptureState::interrupted_partial;
        }

    private:
        CaptureState state_{CaptureState::idle};
        RecordingMode mode_{RecordingMode::timed};
        Timestamp elapsed_{};
        std::uint64_t last_token_{0};
    };
}
