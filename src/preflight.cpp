#include "skyrim_cinema/preflight.h"

#include <atomic>
#include <limits>
#include <set>
#include <stdexcept>

namespace skyrim_cinema
{
    PreflightReport run_preflight(const CameraProfile& profile, const PreflightConditions& conditions)
    {
        static std::atomic<std::uint64_t> next_token{1};

        PreflightReport report;
        bool profile_valid = true;
        try {
            validate_profile(profile);
        } catch (const std::runtime_error& error) {
            profile_valid = false;
            report.errors.emplace_back(error.what());
        }

        const auto require = [&report](bool ready, const char* message) {
            if (!ready) {
                report.errors.emplace_back(message);
            }
        };
        require(conditions.runtime_supported, "Unsupported game runtime.");
        require(conditions.dependencies_ready, "Required dependencies are not ready.");
        require(conditions.capture_adapter_ready, "Capture adapter is not implemented or verified.");
        require(conditions.gameplay_active, "Start requires active gameplay, outside menus and loading.");
        require(!conditions.operation_in_progress, "A recording, playback, setup or finalization is already active.");
        require(conditions.anchors_resolved, "Camera anchors are unresolved.");
        require(conditions.locations_supported, "Selected scene locations are unsupported.");
        require(conditions.storage_writable, "Take storage is not writable.");
        require(conditions.storage_budget_available, "Insufficient estimated take storage.");
        require(conditions.buffer_ready, "Capture buffer is not allocated.");
        require(conditions.limitations_acknowledged, "Recording limitations must be acknowledged.");
        require(!conditions.actors.empty() && conditions.actors.size() <= kMaxActors,
                "Select one through four eligible actors.");

        std::set<ActorId> actors;
        bool invalid_actor = false;
        for (const auto id : conditions.actors) {
            if (id == 0 || !actors.insert(id).second) {
                invalid_actor = true;
                break;
            }
        }
        require(!invalid_actor, "Actor IDs must be distinct and nonzero.");

        bool needs_actor_b = false;
        bool uses_motion = false;
        if (profile_valid) {
            for (const auto& rig : profile.rigs) {
                if (rig.anchor == "actor_b") {
                    needs_actor_b = true;
                }
                if (rig.motion != "fixed") {
                    uses_motion = true;
                }
            }
            if (needs_actor_b && conditions.actors.size() < 2) {
                report.errors.emplace_back("Profile requires at least two selected actors for actor_b anchors.");
            }
            if (uses_motion) {
                require(conditions.camera_motion_supported, "Profile requires unsupported camera motion.");
            }
        }

        if (!conditions.limitations_acknowledged) {
            report.warnings.emplace_back(
                "Capture scope is limited to transforms of selected actors in one loaded location.");
        }
        if (uses_motion) {
            report.warnings.emplace_back(
                "Profile includes dynamic camera motion rigs (follow/dolly/orbit).");
        }

        report.estimated_storage_bytes =
            static_cast<std::uint64_t>(sizeof(SceneFrame)) * static_cast<std::uint64_t>(kMaxFrames);
        report.recording_scope =
            "Single loaded location; " + std::to_string(conditions.actors.size()) +
            " actor track(s); transforms only";

        if (report.errors.empty()) {
            report.verified_ = true;
            report.token_ = next_token.fetch_add(1, std::memory_order_relaxed);
        }
        return report;
    }

    void CaptureClock::start(const PreflightReport& report, RecordingMode mode)
    {
        if (!report.ready() || report.token_ == 0) {
            throw std::runtime_error("Cannot start: preflight failed.");
        }
        if (report.token_ == last_token_) {
            throw std::runtime_error("Cannot start: preflight report was already consumed.");
        }
        if (state_ != CaptureState::idle) {
            throw std::runtime_error("Cannot start: a capture or unfinalized take already exists.");
        }
        last_token_ = report.token_;
        mode_ = mode;
        elapsed_ = Timestamp::zero();
        state_ = CaptureState::recording;
    }

    void CaptureClock::advance(Timestamp active_elapsed)
    {
        if (state_ != CaptureState::recording) {
            throw std::runtime_error("Cannot advance an inactive capture clock.");
        }
        if (active_elapsed < Timestamp::zero()) {
            throw std::runtime_error("Active capture elapsed time cannot be negative.");
        }
        if (mode_ == RecordingMode::timed && active_elapsed >= kRetention - elapsed_) {
            elapsed_ = kRetention;
            stop();
            return;
        }
        if (active_elapsed.count() > std::numeric_limits<Timestamp::rep>::max() - elapsed_.count()) {
            throw std::runtime_error("Capture timestamp overflow.");
        }
        elapsed_ += active_elapsed;
    }

    void CaptureClock::stop()
    {
        if (state_ != CaptureState::recording) {
            throw std::runtime_error("No active capture to stop.");
        }
        state_ = CaptureState::pending_finalization;
    }

    void CaptureClock::interrupt_partial()
    {
        if (state_ != CaptureState::recording) {
            throw std::runtime_error("No active capture to interrupt.");
        }
        state_ = CaptureState::interrupted_partial;
    }

    void CaptureClock::acknowledge_finalized()
    {
        if (state_ != CaptureState::pending_finalization &&
            state_ != CaptureState::interrupted_partial) {
            throw std::runtime_error("No stopped take awaiting finalization.");
        }
        state_ = CaptureState::idle;
    }

    void CaptureClock::fail_finalization()
    {
        if (state_ != CaptureState::pending_finalization &&
            state_ != CaptureState::interrupted_partial) {
            throw std::runtime_error("No stopped take awaiting finalization.");
        }
        state_ = CaptureState::failed_finalization;
    }

    void CaptureClock::reset_after_failure()
    {
        if (state_ != CaptureState::failed_finalization) {
            throw std::runtime_error("Capture clock is not in a failed-finalization state.");
        }
        state_ = CaptureState::idle;
    }
}
