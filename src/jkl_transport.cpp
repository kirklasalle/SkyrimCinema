#include "skyrim_cinema/jkl_transport.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace skyrim_cinema
{
    namespace
    {
        constexpr std::array<double, 4> kShuttleRates{1.0, 2.0, 4.0, 8.0};
        constexpr std::array<const char*, 4> kRateLabels{"1x", "2x", "4x", "8x"};
        constexpr double kJogRate = 0.25;
    }

    void JklTransport::set_duration(Timestamp duration)
    {
        if (duration < Timestamp::zero()) {
            throw std::runtime_error("Transport duration cannot be negative.");
        }
        const bool was_zero = (duration_ == Timestamp::zero());
        duration_ = duration;
        playhead_ = std::clamp(playhead_, Timestamp::zero(), duration_);
        mark_in_ = std::clamp(mark_in_, Timestamp::zero(), duration_);
        if (was_zero && mark_out_ == Timestamp::zero()) {
            mark_out_ = duration_;
        } else {
            mark_out_ = std::clamp(mark_out_, Timestamp::zero(), duration_);
        }
        if (duration_ == Timestamp::zero()) {
            press_k();
        }
    }

    void JklTransport::press_j(bool k_held)
    {
        if (duration_ == Timestamp::zero()) {
            press_k();
            return;
        }
        if (k_held) {
            direction_ = ShuttleDirection::reverse;
            slow_jog_ = true;
            speed_tier_ = 0;
            return;
        }
        if (direction_ == ShuttleDirection::reverse && !slow_jog_) {
            speed_tier_ = std::min(speed_tier_ + 1, static_cast<int>(kShuttleRates.size()) - 1);
        } else {
            direction_ = ShuttleDirection::reverse;
            slow_jog_ = false;
            speed_tier_ = 0;
        }
    }

    void JklTransport::press_k()
    {
        direction_ = ShuttleDirection::paused;
        speed_tier_ = 0;
        slow_jog_ = false;
    }

    void JklTransport::press_l(bool k_held)
    {
        if (duration_ == Timestamp::zero()) {
            press_k();
            return;
        }
        if (k_held) {
            direction_ = ShuttleDirection::forward;
            slow_jog_ = true;
            speed_tier_ = 0;
            return;
        }
        if (direction_ == ShuttleDirection::forward && !slow_jog_) {
            speed_tier_ = std::min(speed_tier_ + 1, static_cast<int>(kShuttleRates.size()) - 1);
        } else {
            direction_ = ShuttleDirection::forward;
            slow_jog_ = false;
            speed_tier_ = 0;
        }
    }

    void JklTransport::toggle_play_pause()
    {
        if (direction_ != ShuttleDirection::paused) {
            press_k();
            return;
        }
        if (duration_ == Timestamp::zero()) {
            return;
        }
        if (playhead_ >= duration_) {
            playhead_ = Timestamp::zero();
        }
        direction_ = ShuttleDirection::forward;
        slow_jog_ = false;
        speed_tier_ = 0;
    }

    void JklTransport::step_frames(int delta_frames, double fps)
    {
        press_k();
        if (!std::isfinite(fps) || fps <= 0.0 || delta_frames == 0) {
            return;
        }
        const auto step_us = static_cast<std::int64_t>(
            std::llround(static_cast<double>(delta_frames) * 1'000'000.0 / fps));
        const auto raw = playhead_.count() + step_us;
        playhead_ = Timestamp{std::clamp<std::int64_t>(raw, 0, duration_.count())};
    }

    void JklTransport::seek(Timestamp time)
    {
        playhead_ = std::clamp(time, Timestamp::zero(), duration_);
    }

    void JklTransport::advance(double delta_seconds)
    {
        if (direction_ == ShuttleDirection::paused || !std::isfinite(delta_seconds) || delta_seconds <= 0.0) {
            return;
        }
        const double current_rate = rate();
        const double delta_us_double = delta_seconds * current_rate * 1'000'000.0;
        if (!std::isfinite(delta_us_double)) {
            return;
        }
        const auto delta_us = static_cast<std::int64_t>(std::llround(delta_us_double));
        const auto target = playhead_.count() + delta_us;
        if (target <= 0) {
            playhead_ = Timestamp::zero();
            if (direction_ == ShuttleDirection::reverse) {
                press_k();
            }
            return;
        }
        if (target >= duration_.count()) {
            playhead_ = duration_;
            if (direction_ == ShuttleDirection::forward) {
                press_k();
            }
            return;
        }
        playhead_ = Timestamp{target};
    }

    void JklTransport::mark_in()
    {
        mark_in_ = playhead_;
        if (mark_out_ <= mark_in_ && playhead_ < duration_) {
            mark_out_ = duration_;
        }
    }

    void JklTransport::mark_out()
    {
        mark_out_ = playhead_;
        if (mark_out_ <= mark_in_ && playhead_ > Timestamp::zero()) {
            mark_in_ = Timestamp::zero();
        }
    }

    double JklTransport::rate() const noexcept
    {
        if (direction_ == ShuttleDirection::paused) {
            return 0.0;
        }
        const double magnitude = slow_jog_ ? kJogRate : kShuttleRates[static_cast<std::size_t>(speed_tier_)];
        return direction_ == ShuttleDirection::forward ? magnitude : -magnitude;
    }

    std::string JklTransport::status_label() const
    {
        if (direction_ == ShuttleDirection::paused) {
            return "PAUSE";
        }
        if (slow_jog_) {
            return direction_ == ShuttleDirection::forward ? "JOG +0.25x" : "JOG -0.25x";
        }
        const auto prefix = direction_ == ShuttleDirection::forward ? "FWD " : "REV ";
        return std::string{prefix} + kRateLabels[static_cast<std::size_t>(speed_tier_)];
    }
}
