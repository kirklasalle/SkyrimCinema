#pragma once

#include "skyrim_cinema/replay_buffer.h"

#include <string>

namespace skyrim_cinema
{
    enum class ShuttleDirection
    {
        paused,
        forward,
        reverse
    };

    // Classic NLE J/K/L shuttle, slow-jog, frame step, and In/Out marker state.
    class JklTransport
    {
    public:
        void set_duration(Timestamp duration);
        void press_j(bool k_held = false);
        void press_k();
        void press_l(bool k_held = false);
        void toggle_play_pause();
        void step_frames(int delta_frames, double fps = 30.0);
        void seek(Timestamp time);
        void advance(double delta_seconds);
        void mark_in();
        void mark_out();

        [[nodiscard]] Timestamp duration() const noexcept { return duration_; }
        [[nodiscard]] Timestamp playhead() const noexcept { return playhead_; }
        [[nodiscard]] Timestamp mark_in_time() const noexcept { return mark_in_; }
        [[nodiscard]] Timestamp mark_out_time() const noexcept { return mark_out_; }
        [[nodiscard]] ShuttleDirection direction() const noexcept { return direction_; }
        [[nodiscard]] double rate() const noexcept;
        [[nodiscard]] std::string status_label() const;

    private:
        Timestamp duration_{};
        Timestamp playhead_{};
        Timestamp mark_in_{};
        Timestamp mark_out_{};
        ShuttleDirection direction_{ShuttleDirection::paused};
        int speed_tier_{0};
        bool slow_jog_{false};
    };
}
