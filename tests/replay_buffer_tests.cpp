#include "skyrim_cinema/replay_buffer.h"
#include "skyrim_cinema/spsc_queue.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>

using namespace std::chrono_literals;
using namespace skyrim_cinema;

namespace
{
    void require(bool condition, const char* message)
    {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    bool near(float actual, double expected, double tolerance = 0.001)
    {
        return std::abs(static_cast<double>(actual) - expected) <= tolerance;
    }

    SceneFrame frame(Timestamp timestamp, float position = 0.0F)
    {
        SceneFrame result;
        result.timestamp = timestamp;
        result.actor_count = 1;
        result.actors[0].id = 1;
        result.actors[0].location_id = 1;
        result.actors[0].position.x = position;
        return result;
    }

    SceneFrame require_sample(const ReplayBuffer& buffer, Timestamp timestamp)
    {
        const auto result = buffer.sample(timestamp);
        require(result.status == SampleStatus::available && result.frame.has_value(),
                "expected an available sample");
        return *result.frame;
    }

    void test_empty_and_reset()
    {
        ReplayBuffer buffer;
        require(buffer.sample(0us).status == SampleStatus::empty, "empty buffer must be reported");
        require(!buffer.sample(0us).frame, "an unavailable sample must not contain a frame");
        require(!buffer.earliest_time() && !buffer.latest_time(), "empty buffer has no time range");
        require(buffer.record(frame(0us)) == RecordStatus::recorded, "first frame should record");
        const auto storage = buffer.frame_storage_bytes();
        buffer.reset();
        require(buffer.frame_count() == 0, "reset must discard retained frames");
        require(buffer.sample(0us).status == SampleStatus::empty, "reset must clear the time range");
        require(buffer.frame_storage_bytes() == storage, "reset should preserve preallocated storage");
        require(buffer.record(frame(0us)) == RecordStatus::recorded, "reset must allow a new timeline");
    }

    void test_invalid_frames()
    {
        ReplayBuffer buffer;
        auto item = frame(-1us);
        require(buffer.record(item) == RecordStatus::negative_timestamp, "negative time must fail");

        item = frame(0us);
        item.actor_count = kMaxActors + 1;
        require(buffer.record(item) == RecordStatus::too_many_actors, "more than four actors must fail");

        item = frame(0us);
        item.actors[0].id = 0;
        require(buffer.record(item) == RecordStatus::invalid_actor_id, "actor ID zero must fail");

        item = frame(0us);
        item.actor_count = 2;
        item.actors[1].id = item.actors[0].id;
        require(buffer.record(item) == RecordStatus::duplicate_actor_id, "duplicate IDs must fail");

        item = frame(0us);
        item.actors[0].position.x = std::numeric_limits<float>::quiet_NaN();
        require(buffer.record(item) == RecordStatus::non_finite_transform, "NaN position must fail");

        item = frame(0us);
        item.actors[0].orientation.w = std::numeric_limits<float>::infinity();
        require(buffer.record(item) == RecordStatus::non_finite_transform, "infinite orientation must fail");

        item = frame(0us);
        item.actors[0].orientation = {0.0F, 0.0F, 0.0F, 0.0F};
        require(buffer.record(item) == RecordStatus::invalid_orientation, "zero orientation must fail");
        require(buffer.frame_count() == 0, "invalid frames must not change the buffer");

        item = frame(0us);
        item.actors[0].orientation = {2.0F, 0.0F, 0.0F, 0.0F};
        item.actors[2].id = 99;
        item.actors[2].position.x = std::numeric_limits<float>::quiet_NaN();
        require(buffer.record(item) == RecordStatus::recorded, "valid orientation should record");
        const auto recorded = require_sample(buffer, 0us);
        require(near(recorded.actors[0].orientation.w, 1.0),
                "orientations must be normalized");
        require(recorded.actors[2].id == 0 && recorded.actors[2].position.x == 0.0F,
                "unused actor tail slots must be zeroed");
        require(buffer.record(frame(0us)) == RecordStatus::non_monotonic_timestamp,
                "duplicate timestamp must fail");
        require(buffer.record(frame(1us)) == RecordStatus::sample_too_soon,
                "samples arriving too quickly must fail");
        require(buffer.frame_count() == 1, "rejected timestamps must not change the buffer");
    }

    void test_interpolation()
    {
        ReplayBuffer buffer;
        auto first = frame(0us, 0.0F);
        auto second = frame(100ms, 10.0F);
        second.actors[0].orientation = {0.0F, 0.0F, 0.0F, 1.0F};
        require(buffer.record(first) == RecordStatus::recorded, "first frame should record");
        require(buffer.record(second) == RecordStatus::recorded, "second frame should record");

        const auto middle = buffer.sample(50ms);
        require(middle.status == SampleStatus::available && middle.frame, "midpoint should be available");
        require(near(middle.frame->actors[0].position.x, 5.0), "position must interpolate");
        require(near(middle.frame->actors[0].orientation.w, std::sqrt(0.5)),
                "rotation scalar must interpolate");
        require(near(middle.frame->actors[0].orientation.z, std::sqrt(0.5)),
                "rotation axis must interpolate");
        require(buffer.sample(100ms).status == SampleStatus::available, "last frame should be available");
        require(buffer.sample(100'001us).status == SampleStatus::outside_retained_window,
                "future time must be rejected");

        // Verify constant angular velocity (SLERP) across a 150-degree yaw turn.
        ReplayBuffer slerp_buffer;
        const double pi = std::acos(-1.0);
        const double full_angle_rad = 150.0 * pi / 180.0;
        auto s0 = frame(0us, 0.0F);
        auto s1 = frame(100ms, 0.0F);
        s1.actors[0].orientation = {
            static_cast<float>(std::cos(full_angle_rad * 0.5)),
            0.0F,
            0.0F,
            static_cast<float>(std::sin(full_angle_rad * 0.5))
        };
        require(slerp_buffer.record(s0) == RecordStatus::recorded, "slerp start should record");
        require(slerp_buffer.record(s1) == RecordStatus::recorded, "slerp end should record");
        const auto quarter = require_sample(slerp_buffer, 25ms);
        const double half_angle = std::acos(std::clamp(static_cast<double>(quarter.actors[0].orientation.w), -1.0, 1.0));
        const double angle_deg = 2.0 * half_angle * 180.0 / pi;
        require(std::abs(angle_deg - 37.5) <= 0.05,
                "SLERP must preserve constant angular velocity within 0.05 deg");

        ReplayBuffer hemisphere;
        first.actors[0].orientation = {1.0F, 0.0F, 0.0F, 0.0F};
        second.actors[0].orientation = {-1.0F, 0.0F, 0.0F, 0.0F};
        require(hemisphere.record(first) == RecordStatus::recorded, "first rotation should record");
        require(hemisphere.record(second) == RecordStatus::recorded, "equivalent rotation should record");
        require(near(require_sample(hemisphere, 50ms).actors[0].orientation.w, 1.0),
                "equivalent quaternion signs must not cause a spin");
    }

    void test_discontinuities_and_missing_actors()
    {
        ReplayBuffer buffer;
        auto first = frame(0us, 0.0F);
        auto moved_cell = frame(40ms, 100.0F);
        moved_cell.actors[0].location_id = 2;
        auto teleported = frame(80ms, 200.0F);
        teleported.actors[0].location_id = 2;
        teleported.actors[0].discontinuity_before = true;
        auto post_teleport = frame(120ms, 240.0F);
        post_teleport.actors[0].location_id = 2;
        auto missing = frame(160ms);
        missing.actor_count = 0;
        auto reappeared = frame(200ms, 300.0F);
        reappeared.actors[0].location_id = 2;

        require(buffer.record(first) == RecordStatus::recorded, "first frame should record");
        require(buffer.record(moved_cell) == RecordStatus::recorded, "cell change should record");
        require(buffer.record(teleported) == RecordStatus::recorded, "teleport should record");
        require(buffer.record(post_teleport) == RecordStatus::recorded, "post-teleport should record");
        require(buffer.record(missing) == RecordStatus::recorded, "missing actor should record");
        require(buffer.record(reappeared) == RecordStatus::recorded, "reappearing actor should record");

        require(near(require_sample(buffer, 20ms).actors[0].position.x, 0.0),
                "cell changes must not be interpolated");
        require(near(require_sample(buffer, 60ms).actors[0].position.x, 100.0),
                "teleports must not be interpolated");
        require(require_sample(buffer, 80ms).actors[0].discontinuity_before,
                "exact teleport sample must retain discontinuity_before");
        const auto after_teleport = require_sample(buffer, 100ms);
        require(near(after_teleport.actors[0].position.x, 220.0),
                "motion after a teleport must interpolate normally");
        require(!after_teleport.actors[0].discontinuity_before,
                "interpolated samples after a teleport must not repeat discontinuity_before");
        require(require_sample(buffer, 140ms).actor_count == 1,
                "an actor remains present until the recorded removal");
        require(require_sample(buffer, 160ms).actor_count == 0,
                "an actor must be absent at the recorded removal");
        require(require_sample(buffer, 180ms).actor_count == 0,
                "an actor must remain absent until its recorded return");
        require(require_sample(buffer, 200ms).actor_count == 1,
                "an actor must reappear at its recorded return");
    }

    void test_actor_identity_and_order()
    {
        ReplayBuffer buffer;
        auto first = frame(0us);
        first.actor_count = 2;
        first.actors[1].id = 2;
        first.actors[1].location_id = 1;
        first.actors[1].position.x = 100.0F;

        auto second = frame(40ms, 200.0F);
        second.actor_count = 3;
        second.actors[0].id = 2;
        second.actors[1].id = 1;
        second.actors[1].location_id = 1;
        second.actors[1].position.x = 10.0F;
        second.actors[2].id = 3;
        second.actors[2].location_id = 1;
        second.actors[2].position.x = 300.0F;

        require(buffer.record(first) == RecordStatus::recorded, "first actors should record");
        require(buffer.record(second) == RecordStatus::recorded, "reordered actors should record");
        const auto middle = buffer.sample(20ms);
        require(middle.status == SampleStatus::available && middle.frame,
                "reordered actors should be sampleable");
        require(middle.frame->actor_count == 2, "new actors must not appear before their first sample");
        require(middle.frame->actors[0].id == 1 && near(middle.frame->actors[0].position.x, 5.0),
                "the first actor must be matched by ID");
        require(middle.frame->actors[1].id == 2 && near(middle.frame->actors[1].position.x, 150.0),
                "the second actor must be matched by ID");
        require(require_sample(buffer, 40ms).actor_count == 3, "new actor must appear at its first sample");
    }

    void test_gaps()
    {
        ReplayBuffer buffer;
        require(buffer.record(frame(0us)) == RecordStatus::recorded, "first frame should record");
        require(buffer.record(frame(101ms, 10.0F)) == RecordStatus::recorded, "later frame should record");
        require(buffer.sample(50ms).status == SampleStatus::interpolation_gap,
                "large gaps must be reported, not invented");
        require(!buffer.sample(50ms).frame, "a gap must not contain a success-shaped frame");
        require(buffer.sample(101ms).status == SampleStatus::available,
                "an exact frame remains available after a gap");
    }

    void test_twenty_minute_rolling_buffer()
    {
        ReplayBuffer buffer;
        constexpr std::int64_t samples_per_second = 30;
        constexpr std::int64_t total_seconds = 22 * 60;
        constexpr std::int64_t last_index = total_seconds * samples_per_second;

        for (std::int64_t index = 0; index <= last_index; ++index) {
            const Timestamp timestamp{index * 1'000'000 / samples_per_second};
            SceneFrame item;
            item.timestamp = timestamp;
            item.actor_count = kMaxActors;
            for (std::size_t actor = 0; actor < kMaxActors; ++actor) {
                item.actors[actor].id = static_cast<ActorId>(actor + 1);
                item.actors[actor].location_id = 1;
                item.actors[actor].position.x =
                    static_cast<float>(static_cast<double>(timestamp.count()) / 1'000'000.0 +
                                       static_cast<double>(actor));
            }
            require(buffer.record(item) == RecordStatus::recorded, "30 Hz capture must fit in the buffer");
        }

        require(buffer.latest_time() == Timestamp{1320s}, "latest time must be 22 minutes");
        require(buffer.earliest_time() == Timestamp{120s}, "rolling window must retain exactly 20 minutes");
        require(buffer.sample(120s - 1us).status == SampleStatus::outside_retained_window,
                "expired samples must not be accessible");
        require(buffer.frame_count() <= kMaxFrames, "frame count must remain bounded");
        require(buffer.frame_storage_bytes() <= 16U * 1024U * 1024U,
                "preallocated transform storage must stay within 16 MiB");

        const auto start = buffer.sample(120s);
        const auto middle = buffer.sample(120s + 16'666us);
        const auto end = buffer.sample(1320s);
        require(start.status == SampleStatus::available && start.frame &&
                    middle.status == SampleStatus::available && middle.frame &&
                    end.status == SampleStatus::available && end.frame,
                "start, interpolated midpoint, and end must be available");
        require(start.frame->actor_count == kMaxActors && end.frame->actor_count == kMaxActors,
                "all four tracks must remain available");
        for (std::size_t actor = 0; actor < kMaxActors; ++actor) {
            require(start.frame->actors[actor].id == actor + 1, "actor IDs must remain stable");
            require(near(start.frame->actors[actor].position.x, 120.0 + static_cast<double>(actor)),
                    "earliest retained actor state is incorrect");
            require(near(middle.frame->actors[actor].position.x, 120.016666 + static_cast<double>(actor)),
                    "interpolated actor state is incorrect");
            require(near(end.frame->actors[actor].position.x, 1320.0 + static_cast<double>(actor)),
                    "latest actor state is incorrect");
        }

        SceneFrame off_grid;
        off_grid.timestamp = 1320s + 40ms;
        off_grid.actor_count = kMaxActors;
        for (std::size_t actor = 0; actor < kMaxActors; ++actor) {
            off_grid.actors[actor].id = static_cast<ActorId>(actor + 1);
            off_grid.actors[actor].location_id = 1;
            off_grid.actors[actor].position.x = static_cast<float>(1320.04 + static_cast<double>(actor));
        }
        require(buffer.record(off_grid) == RecordStatus::recorded, "off-grid frame should record");
        require(buffer.earliest_time() == Timestamp{120s + 40ms},
                "an off-grid window must still retain exactly 20 minutes");
        const auto boundary = buffer.sample(120s + 40ms);
        require(boundary.status == SampleStatus::available && boundary.frame,
                "off-grid window boundary must interpolate");
        require(near(boundary.frame->actors[0].position.x, 120.04),
                "boundary interpolation must retain its preceding sample");
        require(buffer.sample(120s + 40ms - 1us).status == SampleStatus::outside_retained_window,
                "the retained interpolation anchor must not be externally accessible");
        std::cout << "  22 simulated minutes, " << buffer.frame_count() << " retained frames, "
                  << buffer.frame_storage_bytes() << " bytes of preallocated frame storage\n";
    }

    void test_minimum_interval_and_repeated_wraparound()
    {
        ReplayBuffer buffer;
        const auto final_index = static_cast<std::int64_t>(kMaxFrames) * 2 + 10;
        for (std::int64_t index = 0; index <= final_index; ++index) {
            const Timestamp timestamp{index * kMinSampleInterval.count()};
            require(buffer.record(frame(timestamp, static_cast<float>(index))) == RecordStatus::recorded,
                    "the fastest allowed samples must fit through repeated wraparound");
        }
        const Timestamp latest{final_index * kMinSampleInterval.count()};
        require(buffer.latest_time() == latest, "latest time must survive wraparound");
        require(buffer.earliest_time() == latest - kRetention,
                "the full window must survive wraparound at the minimum interval");
        require(buffer.frame_count() <= kMaxFrames, "wraparound must not exceed the frame capacity");
        require(buffer.sample(latest - kRetention).status == SampleStatus::available,
                "the off-grid start must remain sampleable after repeated wraparound");
    }

    void test_spsc_queue()
    {
        SpscQueue<SceneFrame, 4> queue;
        require(queue.empty() && queue.capacity() == 4 && queue.dropped_count() == 0,
                "new SPSC queue must be empty");

        SceneFrame popped;
        require(!queue.try_pop(popped), "empty queue pop must return false");

        for (int i = 0; i < 4; ++i) {
            require(queue.try_push(frame(Timestamp{i * 40'000}, static_cast<float>(i))),
                    "push within capacity must succeed");
        }
        require(!queue.try_push(frame(200ms, 99.0F)), "full queue must reject push");
        require(queue.dropped_count() == 1, "full queue rejection must increment dropped_count");

        for (int i = 0; i < 4; ++i) {
            require(queue.try_pop(popped), "pop must return queued frame");
            require(popped.timestamp == Timestamp{i * 40'000} &&
                    near(popped.actors[0].position.x, static_cast<double>(i)),
                    "FIFO order must be preserved");
        }
        require(queue.empty(), "drained queue must be empty");

        for (int round = 0; round < 10; ++round) {
            require(queue.try_push(frame(Timestamp{(round + 10) * 40'000}, static_cast<float>(round))),
                    "wraparound push must succeed");
            require(queue.try_pop(popped) &&
                    popped.timestamp == Timestamp{(round + 10) * 40'000},
                    "wraparound pop must match");
        }
    }

    void test_spsc_queue_concurrent()
    {
        constexpr int kItemCount = 10000;
        SpscQueue<SceneFrame, 16> queue;
        std::atomic<bool> producer_done{false};
        std::atomic<int> consumed{0};
        std::atomic<bool> order_error{false};

        std::thread producer([&]() {
            for (int i = 0; i < kItemCount; ++i) {
                const auto f = frame(Timestamp{static_cast<std::int64_t>(i) * 40'000}, static_cast<float>(i));
                while (!queue.try_push(f)) {
                    std::this_thread::yield();
                }
            }
            producer_done.store(true, std::memory_order_release);
        });

        std::thread consumer([&]() {
            SceneFrame popped;
            int expected = 0;
            while (expected < kItemCount) {
                if (queue.try_pop(popped)) {
                    if (popped.timestamp != Timestamp{static_cast<std::int64_t>(expected) * 40'000} ||
                        !near(popped.actors[0].position.x, static_cast<double>(expected))) {
                        order_error.store(true, std::memory_order_release);
                        break;
                    }
                    ++expected;
                    consumed.store(expected, std::memory_order_relaxed);
                } else {
                    if (producer_done.load(std::memory_order_acquire) && queue.empty()) {
                        break;
                    }
                    std::this_thread::yield();
                }
            }
        });

        producer.join();
        consumer.join();
        require(!order_error.load(), "concurrent SPSC queue preserved out-of-order or corrupted frame");
        require(consumed.load() == kItemCount, "concurrent SPSC queue lost items");
        require(queue.empty(), "concurrent SPSC queue must be empty after drain");
    }
}

int main()
{
    struct Test
    {
        const char* name;
        void (*run)();
    };
    const Test tests[]{
        {"empty and reset", test_empty_and_reset},
        {"invalid frames", test_invalid_frames},
        {"interpolation", test_interpolation},
        {"discontinuities and missing actors", test_discontinuities_and_missing_actors},
        {"actor identity and order", test_actor_identity_and_order},
        {"gaps", test_gaps},
        {"20-minute rolling buffer", test_twenty_minute_rolling_buffer},
        {"minimum interval and repeated wraparound", test_minimum_interval_and_repeated_wraparound},
        {"spsc snapshot queue", test_spsc_queue},
        {"spsc concurrent producer/consumer", test_spsc_queue_concurrent}
    };

    int failures = 0;
    for (const auto& test : tests) {
        try {
            test.run();
            std::cout << "PASS: " << test.name << '\n';
        } catch (const std::runtime_error& error) {
            ++failures;
            std::cerr << "FAIL: " << test.name << ": " << error.what() << '\n';
        }
    }
    return failures == 0 ? 0 : 1;
}
