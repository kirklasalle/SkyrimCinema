#include "skyrim_cinema/replay_buffer.h"

#include <algorithm>
#include <cmath>

namespace skyrim_cinema
{
    namespace
    {
        bool is_finite(const Vector3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool is_finite(const Quaternion& value)
        {
            return std::isfinite(value.w) && std::isfinite(value.x) &&
                   std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool normalize(Quaternion& value)
        {
            const auto w = static_cast<double>(value.w);
            const auto x = static_cast<double>(value.x);
            const auto y = static_cast<double>(value.y);
            const auto z = static_cast<double>(value.z);
            const double length_squared = w * w + x * x + y * y + z * z;
            if (!std::isfinite(length_squared) || length_squared < 1.0e-12) {
                return false;
            }

            const double scale = 1.0 / std::sqrt(length_squared);
            value.w = static_cast<float>(w * scale);
            value.x = static_cast<float>(x * scale);
            value.y = static_cast<float>(y * scale);
            value.z = static_cast<float>(z * scale);
            return true;
        }

        float interpolate(float start, float end, double amount)
        {
            return static_cast<float>(
                static_cast<double>(start) +
                (static_cast<double>(end) - static_cast<double>(start)) * amount);
        }

        bool interpolate(Quaternion start, Quaternion end, double amount, Quaternion& result)
        {
            double dot =
                static_cast<double>(start.w) * end.w +
                static_cast<double>(start.x) * end.x +
                static_cast<double>(start.y) * end.y +
                static_cast<double>(start.z) * end.z;
            if (dot < 0.0) {
                end.w = -end.w;
                end.x = -end.x;
                end.y = -end.y;
                end.z = -end.z;
                dot = -dot;
            }
            dot = std::min(dot, 1.0);

            if (dot >= 0.9995) {
                result = {
                    interpolate(start.w, end.w, amount),
                    interpolate(start.x, end.x, amount),
                    interpolate(start.y, end.y, amount),
                    interpolate(start.z, end.z, amount)
                };
                return normalize(result);
            }

            const double theta = std::acos(dot);
            const double sin_theta = std::sin(theta);
            const double weight_start = std::sin((1.0 - amount) * theta) / sin_theta;
            const double weight_end = std::sin(amount * theta) / sin_theta;
            result = {
                static_cast<float>(static_cast<double>(start.w) * weight_start + static_cast<double>(end.w) * weight_end),
                static_cast<float>(static_cast<double>(start.x) * weight_start + static_cast<double>(end.x) * weight_end),
                static_cast<float>(static_cast<double>(start.y) * weight_start + static_cast<double>(end.y) * weight_end),
                static_cast<float>(static_cast<double>(start.z) * weight_start + static_cast<double>(end.z) * weight_end)
            };
            return normalize(result);
        }

        Timestamp window_start(Timestamp latest)
        {
            return latest > kRetention ? latest - kRetention : Timestamp::zero();
        }
    }

    ReplayBuffer::ReplayBuffer() : frames_(kMaxFrames) {}

    RecordStatus ReplayBuffer::record(const SceneFrame& frame)
    {
        if (frame.timestamp < Timestamp::zero()) {
            return RecordStatus::negative_timestamp;
        }
        if (frame.actor_count > kMaxActors) {
            return RecordStatus::too_many_actors;
        }
        if (count_ != 0) {
            const auto previous = frame_at(count_ - 1).timestamp;
            if (frame.timestamp <= previous) {
                return RecordStatus::non_monotonic_timestamp;
            }
            if (frame.timestamp - previous < kMinSampleInterval) {
                return RecordStatus::sample_too_soon;
            }
        }

        SceneFrame normalized = frame;
        for (std::size_t index = 0; index < normalized.actor_count; ++index) {
            auto& actor = normalized.actors[index];
            if (actor.id == 0) {
                return RecordStatus::invalid_actor_id;
            }
            for (std::size_t previous = 0; previous < index; ++previous) {
                if (normalized.actors[previous].id == actor.id) {
                    return RecordStatus::duplicate_actor_id;
                }
            }
            if (!is_finite(actor.position) || !is_finite(actor.orientation)) {
                return RecordStatus::non_finite_transform;
            }
            if (!normalize(actor.orientation)) {
                return RecordStatus::invalid_orientation;
            }
        }
        for (std::size_t index = normalized.actor_count; index < kMaxActors; ++index) {
            normalized.actors[index] = ActorState{};
        }

        const Timestamp cutoff = window_start(frame.timestamp);
        std::size_t expired = 0;
        // Retain one sample before the window for interpolation at its boundary.
        while (count_ - expired > 1 && frame_at(expired + 1).timestamp <= cutoff) {
            ++expired;
        }
        if (count_ - expired == frames_.size()) {
            return RecordStatus::buffer_capacity_exceeded;
        }

        first_ = (first_ + expired) % frames_.size();
        count_ -= expired;
        frame_at(count_) = normalized;
        ++count_;
        return RecordStatus::recorded;
    }

    SampleResult ReplayBuffer::sample(Timestamp timestamp) const
    {
        if (count_ == 0) {
            return {SampleStatus::empty, {}};
        }
        if (timestamp < *earliest_time() || timestamp > frame_at(count_ - 1).timestamp) {
            return {SampleStatus::outside_retained_window, {}};
        }

        std::size_t first = 0;
        std::size_t last = count_;
        while (first < last) {
            const std::size_t middle = first + (last - first) / 2;
            if (frame_at(middle).timestamp < timestamp) {
                first = middle + 1;
            } else {
                last = middle;
            }
        }

        if (first < count_ && frame_at(first).timestamp == timestamp) {
            return {SampleStatus::available, frame_at(first)};
        }

        const SceneFrame& before = frame_at(first - 1);
        const SceneFrame& after = frame_at(first);
        const Timestamp gap = after.timestamp - before.timestamp;
        if (gap > kMaxInterpolationGap) {
            return {SampleStatus::interpolation_gap, {}};
        }

        const double amount =
            static_cast<double>((timestamp - before.timestamp).count()) /
            static_cast<double>(gap.count());
        SceneFrame result = before;
        result.timestamp = timestamp;

        for (std::size_t index = 0; index < result.actor_count; ++index) {
            auto& actor = result.actors[index];
            actor.discontinuity_before = false;
            const auto end = after.actors.begin() + static_cast<std::ptrdiff_t>(after.actor_count);
            const auto next = std::find_if(after.actors.begin(), end, [&actor](const ActorState& item) {
                return item.id == actor.id;
            });
            if (next == end || next->discontinuity_before || next->location_id != actor.location_id) {
                continue;
            }
            actor.position.x = interpolate(actor.position.x, next->position.x, amount);
            actor.position.y = interpolate(actor.position.y, next->position.y, amount);
            actor.position.z = interpolate(actor.position.z, next->position.z, amount);
            Quaternion orientation;
            if (!interpolate(actor.orientation, next->orientation, amount, orientation)) {
                return {SampleStatus::invalid_interpolation, {}};
            }
            actor.orientation = orientation;
        }

        return {SampleStatus::available, result};
    }

    std::optional<Timestamp> ReplayBuffer::earliest_time() const
    {
        if (count_ == 0) {
            return std::nullopt;
        }
        return std::max(frame_at(0).timestamp, window_start(frame_at(count_ - 1).timestamp));
    }

    std::optional<Timestamp> ReplayBuffer::latest_time() const
    {
        if (count_ == 0) {
            return std::nullopt;
        }
        return frame_at(count_ - 1).timestamp;
    }

    std::size_t ReplayBuffer::frame_count() const
    {
        return count_;
    }

    std::size_t ReplayBuffer::frame_storage_bytes() const
    {
        return frames_.capacity() * sizeof(SceneFrame);
    }

    void ReplayBuffer::reset()
    {
        first_ = 0;
        count_ = 0;
    }

    const SceneFrame& ReplayBuffer::frame_at(std::size_t index) const
    {
        return frames_[(first_ + index) % frames_.size()];
    }

    SceneFrame& ReplayBuffer::frame_at(std::size_t index)
    {
        return frames_[(first_ + index) % frames_.size()];
    }
}
