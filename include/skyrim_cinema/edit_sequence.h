#pragma once

#include "skyrim_cinema/replay_buffer.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace skyrim_cinema
{
    inline constexpr std::size_t kMaxSequenceClips = 10'000;

    enum class TransitionType : std::uint8_t
    {
        none = 0,
        fade_black = 1,
        fade_white = 2,
        cross_dissolve = 3,
        dip_black = 4,
        wipe_left = 5,
        wipe_right = 6,
    };

    struct TransitionSpec
    {
        TransitionType type{TransitionType::none};
        Timestamp duration{};
    };

    struct EditClip
    {
        std::string id;
        std::string take_id;
        Timestamp take_duration{};
        Timestamp source_in{};
        Timestamp source_out{};
        std::string camera_id;

        std::string label{};
        double speed{1.0};
        float opacity{1.0F};
        float volume{1.0F};
        bool muted{false};
        TransitionSpec transition_in{};
        TransitionSpec transition_out{};
    };

    struct SequenceSample
    {
        std::string clip_id;
        std::string take_id;
        std::string camera_id;
        Timestamp source_time{};

        std::size_t clip_index{0};
        Timestamp clip_local_time{};
        Timestamp clip_duration{};
        float opacity{1.0F};
        float volume{1.0F};
        bool muted{false};
        TransitionType active_transition{TransitionType::none};
        float transition_progress{0.0F};
        bool transition_is_outgoing{false};
        std::string blend_partner_take_id{};
        std::string blend_partner_camera_id{};
        Timestamp blend_partner_source_time{};
    };

    [[nodiscard]] Timestamp clip_timeline_duration(const EditClip& clip) noexcept;
    [[nodiscard]] const char* transition_type_label(TransitionType type) noexcept;
    [[nodiscard]] TransitionType parse_transition_type(std::string_view text) noexcept;

    // Non-destructive cut & transition track. Source data is never modified by edits.
    class EditSequence
    {
    public:
        void append(EditClip clip);
        void insert_at(std::size_t index, EditClip clip);
        void trim(const std::string& id, Timestamp source_in, Timestamp source_out);
        void move(const std::string& id, std::size_t destination);
        void remove(const std::string& id);
        void split(const std::string& id, Timestamp sequence_time, const std::string& right_clip_id);
        void duplicate(const std::string& id, const std::string& copy_id);
        void update_clip_properties(
            const std::string& id,
            double speed,
            float opacity,
            float volume,
            bool muted,
            TransitionSpec transition_in,
            TransitionSpec transition_out,
            std::string_view camera_id = {},
            std::optional<std::string_view> label = std::nullopt);

        [[nodiscard]] Timestamp duration() const { return total_duration_; }
        [[nodiscard]] std::optional<SequenceSample> sample(Timestamp time) const;
        [[nodiscard]] const std::vector<EditClip>& clips() const { return clips_; }
        [[nodiscard]] const std::vector<Timestamp>& clip_ends() const { return clip_ends_; }

    private:
        [[nodiscard]] std::size_t index_of(const std::string& id) const;
        void rebuild_index();

        std::vector<EditClip> clips_;
        std::vector<Timestamp> clip_ends_;
        Timestamp total_duration_{};
    };

    void save_sequence_project(const EditSequence& sequence, const std::filesystem::path& path);
    [[nodiscard]] EditSequence load_sequence_project(const std::filesystem::path& path);
} // namespace skyrim_cinema
