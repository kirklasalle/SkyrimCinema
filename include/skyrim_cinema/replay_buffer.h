#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace skyrim_cinema
{
    using Timestamp = std::chrono::microseconds;
    using ActorId = std::uint64_t;
    using LocationId = std::uint64_t;

    inline constexpr std::size_t kMaxActors = 4;
    inline constexpr Timestamp kRetention = std::chrono::minutes{20};
    inline constexpr Timestamp kMinSampleInterval{33'333};
    inline constexpr Timestamp kMaxInterpolationGap = std::chrono::milliseconds{100};
    inline constexpr std::size_t kMaxFrames =
        static_cast<std::size_t>(kRetention.count() / kMinSampleInterval.count()) + 2;

    struct Vector3
    {
        float x{};
        float y{};
        float z{};
    };

    struct Quaternion
    {
        float w{1.0F};
        float x{};
        float y{};
        float z{};
    };

    struct ActorState
    {
        ActorId id{};
        LocationId location_id{};
        Vector3 position{};
        Quaternion orientation{};
        bool discontinuity_before{};
    };

    struct SceneFrame
    {
        Timestamp timestamp{};
        std::array<ActorState, kMaxActors> actors{};
        std::size_t actor_count{};
    };

    enum class RecordStatus
    {
        recorded,
        negative_timestamp,
        too_many_actors,
        invalid_actor_id,
        duplicate_actor_id,
        non_finite_transform,
        invalid_orientation,
        non_monotonic_timestamp,
        sample_too_soon,
        buffer_capacity_exceeded
    };

    enum class SampleStatus
    {
        available,
        empty,
        outside_retained_window,
        interpolation_gap,
        invalid_interpolation
    };

    struct SampleResult
    {
        SampleStatus status{SampleStatus::empty};
        std::optional<SceneFrame> frame{};
    };

    class ReplayBuffer
    {
    public:
        ReplayBuffer();
        ReplayBuffer(const ReplayBuffer&) = delete;
        ReplayBuffer& operator=(const ReplayBuffer&) = delete;
        ReplayBuffer(ReplayBuffer&&) = delete;
        ReplayBuffer& operator=(ReplayBuffer&&) = delete;

        [[nodiscard]] RecordStatus record(const SceneFrame& frame);
        [[nodiscard]] SampleResult sample(Timestamp timestamp) const;
        [[nodiscard]] std::optional<Timestamp> earliest_time() const;
        [[nodiscard]] std::optional<Timestamp> latest_time() const;
        [[nodiscard]] std::size_t frame_count() const;
        [[nodiscard]] std::size_t frame_storage_bytes() const;

        void reset();

    private:
        [[nodiscard]] const SceneFrame& frame_at(std::size_t index) const;
        [[nodiscard]] SceneFrame& frame_at(std::size_t index);

        std::vector<SceneFrame> frames_;
        std::size_t first_{};
        std::size_t count_{};
    };
}
