#include "skyrim_cinema/edit_sequence.h"
#include "skyrim_cinema/camera_profiles.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace skyrim_cinema
{
    namespace
    {
        [[nodiscard]] std::string to_lower_ascii(std::string_view text)
        {
            std::string out(text);
            std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            return out;
        }

        void normalize_transition(TransitionSpec& spec, Timestamp max_duration) noexcept
        {
            if (spec.type == TransitionType::none || spec.duration <= Timestamp::zero() ||
                max_duration <= Timestamp::zero()) {
                spec.duration = Timestamp::zero();
                return;
            }
            if (spec.duration > max_duration) {
                spec.duration = max_duration;
            }
        }

        void validate_and_normalize(EditClip& clip)
        {
            if (!is_valid_identifier(clip.id) ||
                !is_valid_identifier(clip.take_id) ||
                !is_valid_identifier(clip.camera_id)) {
                throw std::runtime_error(
                    "Clip, take, and camera IDs must use 1-64 lowercase letters, digits, hyphens or underscores.");
            }
            if (clip.source_in < Timestamp::zero() || clip.source_out <= clip.source_in ||
                clip.source_out > clip.take_duration) {
                throw std::runtime_error("Clip range must be nonempty and within the source take.");
            }
            if (!std::isfinite(clip.speed)) {
                throw std::runtime_error("Clip speed must be finite.");
            }
            clip.speed = std::clamp(clip.speed, 0.25, 4.0);
            if (!std::isfinite(clip.opacity)) {
                clip.opacity = 1.0F;
            }
            clip.opacity = std::clamp(clip.opacity, 0.0F, 1.0F);
            if (!std::isfinite(clip.volume)) {
                clip.volume = 1.0F;
            }
            clip.volume = std::clamp(clip.volume, 0.0F, 2.0F);

            const Timestamp tl_dur = clip_timeline_duration(clip);
            const Timestamp half_dur{std::max<Timestamp::rep>(0, tl_dur.count() / 2)};
            normalize_transition(clip.transition_in, half_dur);
            normalize_transition(clip.transition_out, half_dur);
        }

        std::string random_hex_suffix()
        {
            std::uint64_t val = 0;
            if (BCryptGenRandom(
                    nullptr,
                    reinterpret_cast<PUCHAR>(&val),
                    static_cast<ULONG>(sizeof(val)),
                    BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
                throw std::runtime_error("Cannot generate secure temporary project filename.");
            }
            static constexpr char kHex[] = "0123456789abcdef";
            std::string hex(16, '0');
            for (std::size_t i = 0; i < 16; ++i) {
                hex[15 - i] = kHex[(val >> (i * 4)) & 0xF];
            }
            return hex;
        }
    } // namespace

    Timestamp clip_timeline_duration(const EditClip& clip) noexcept
    {
        if (clip.source_out <= clip.source_in) {
            return Timestamp::zero();
        }
        const Timestamp raw = clip.source_out - clip.source_in;
        const double spd = std::clamp(std::isfinite(clip.speed) ? clip.speed : 1.0, 0.25, 4.0);
        if (spd == 1.0) {
            return raw;
        }
        const auto scaled = static_cast<Timestamp::rep>(
            std::llround(static_cast<double>(raw.count()) / spd));
        return Timestamp{std::max<Timestamp::rep>(1, scaled)};
    }

    const char* transition_type_label(TransitionType type) noexcept
    {
        switch (type) {
        case TransitionType::none:
            return "Cut";
        case TransitionType::fade_black:
            return "Fade Black";
        case TransitionType::fade_white:
            return "Fade White";
        case TransitionType::cross_dissolve:
            return "Cross Dissolve";
        case TransitionType::dip_black:
            return "Dip Black";
        case TransitionType::wipe_left:
            return "Wipe Left";
        case TransitionType::wipe_right:
            return "Wipe Right";
        }
        return "Cut";
    }

    TransitionType parse_transition_type(std::string_view text) noexcept
    {
        const std::string lower = to_lower_ascii(text);
        if (lower == "fade_black" || lower == "fade black") {
            return TransitionType::fade_black;
        }
        if (lower == "fade_white" || lower == "fade white") {
            return TransitionType::fade_white;
        }
        if (lower == "cross_dissolve" || lower == "cross dissolve" || lower == "dissolve") {
            return TransitionType::cross_dissolve;
        }
        if (lower == "dip_black" || lower == "dip black") {
            return TransitionType::dip_black;
        }
        if (lower == "wipe_left" || lower == "wipe left") {
            return TransitionType::wipe_left;
        }
        if (lower == "wipe_right" || lower == "wipe right") {
            return TransitionType::wipe_right;
        }
        return TransitionType::none;
    }

    void EditSequence::append(EditClip clip)
    {
        insert_at(clips_.size(), std::move(clip));
    }

    void EditSequence::insert_at(std::size_t index, EditClip clip)
    {
        if (index > clips_.size()) {
            throw std::runtime_error("Insert destination is outside the sequence.");
        }
        validate_and_normalize(clip);
        if (clips_.size() >= kMaxSequenceClips) {
            throw std::runtime_error("Sequence clip capacity exceeded.");
        }
        for (const auto& existing : clips_) {
            if (existing.id == clip.id) {
                throw std::runtime_error("Clip occurrence ID already exists.");
            }
            if (existing.take_id == clip.take_id && existing.take_duration != clip.take_duration) {
                throw std::runtime_error(
                    "Clip take duration conflicts with an existing reference to the same take.");
            }
        }
        const auto total = total_duration_.count();
        const auto length = clip_timeline_duration(clip).count();
        if (length > std::numeric_limits<Timestamp::rep>::max() - total) {
            throw std::runtime_error("Sequence duration overflow.");
        }
        clips_.insert(clips_.begin() + static_cast<std::ptrdiff_t>(index), std::move(clip));
        rebuild_index();
    }

    void EditSequence::trim(const std::string& id, Timestamp source_in, Timestamp source_out)
    {
        const auto index = index_of(id);
        auto edited = clips_[index];
        edited.source_in = source_in;
        edited.source_out = source_out;
        validate_and_normalize(edited);
        const auto other = total_duration_ - clip_timeline_duration(clips_[index]);
        if (clip_timeline_duration(edited).count() >
            std::numeric_limits<Timestamp::rep>::max() - other.count()) {
            throw std::runtime_error("Sequence duration overflow.");
        }
        clips_[index] = std::move(edited);
        rebuild_index();
    }

    void EditSequence::move(const std::string& id, std::size_t destination)
    {
        const auto index = index_of(id);
        if (destination >= clips_.size()) {
            throw std::runtime_error("Destination is outside the sequence.");
        }
        if (index < destination) {
            std::rotate(clips_.begin() + static_cast<std::ptrdiff_t>(index),
                        clips_.begin() + static_cast<std::ptrdiff_t>(index + 1),
                        clips_.begin() + static_cast<std::ptrdiff_t>(destination + 1));
        } else if (destination < index) {
            std::rotate(clips_.begin() + static_cast<std::ptrdiff_t>(destination),
                        clips_.begin() + static_cast<std::ptrdiff_t>(index),
                        clips_.begin() + static_cast<std::ptrdiff_t>(index + 1));
        }
        rebuild_index();
    }

    void EditSequence::remove(const std::string& id)
    {
        const auto index = index_of(id);
        clips_.erase(clips_.begin() + static_cast<std::ptrdiff_t>(index));
        rebuild_index();
    }

    void EditSequence::split(
        const std::string& id,
        Timestamp sequence_time,
        const std::string& right_clip_id)
    {
        if (!is_valid_identifier(right_clip_id)) {
            throw std::runtime_error("Right clip ID must be a valid identifier.");
        }
        for (const auto& existing : clips_) {
            if (existing.id == right_clip_id) {
                throw std::runtime_error("Split right clip ID already exists.");
            }
        }

        const auto index = index_of(id);
        const Timestamp clip_start = (index == 0) ? Timestamp::zero() : clip_ends_[index - 1];
        const Timestamp clip_end = clip_ends_[index];
        if (sequence_time <= clip_start || sequence_time >= clip_end) {
            throw std::runtime_error("Split playhead must lie strictly inside the selected clip.");
        }
        if (clips_.size() >= kMaxSequenceClips) {
            throw std::runtime_error("Sequence clip capacity exceeded.");
        }

        const EditClip orig = clips_[index];
        const Timestamp local_offset = sequence_time - clip_start;
        const auto source_offset = static_cast<Timestamp::rep>(
            std::llround(static_cast<double>(local_offset.count()) * orig.speed));
        const Timestamp split_source = orig.source_in + Timestamp{source_offset};
        if (split_source <= orig.source_in || split_source >= orig.source_out) {
            throw std::runtime_error("Split point collapses one half to zero source duration.");
        }

        EditClip left = orig;
        left.source_out = split_source;
        left.transition_out = TransitionSpec{};
        validate_and_normalize(left);

        EditClip right = orig;
        right.id = right_clip_id;
        right.source_in = split_source;
        right.transition_in = TransitionSpec{};
        validate_and_normalize(right);

        clips_[index] = std::move(left);
        clips_.insert(clips_.begin() + static_cast<std::ptrdiff_t>(index + 1), std::move(right));
        rebuild_index();
    }

    void EditSequence::duplicate(const std::string& id, const std::string& copy_id)
    {
        const auto index = index_of(id);
        EditClip copy = clips_[index];
        copy.id = copy_id;
        insert_at(index + 1, std::move(copy));
    }

    void EditSequence::update_clip_properties(
        const std::string& id,
        double speed,
        float opacity,
        float volume,
        bool muted,
        TransitionSpec transition_in,
        TransitionSpec transition_out,
        std::string_view camera_id,
        std::optional<std::string_view> label)
    {
        const auto index = index_of(id);
        EditClip updated = clips_[index];
        updated.speed = speed;
        updated.opacity = opacity;
        updated.volume = volume;
        updated.muted = muted;
        updated.transition_in = transition_in;
        updated.transition_out = transition_out;
        if (!camera_id.empty()) {
            updated.camera_id = std::string{camera_id};
        }
        if (label.has_value()) {
            updated.label = std::string{*label};
        }
        validate_and_normalize(updated);
        clips_[index] = std::move(updated);
        rebuild_index();
    }

    std::optional<SequenceSample> EditSequence::sample(Timestamp time) const
    {
        if (time < Timestamp::zero()) {
            throw std::runtime_error("Sequence time cannot be negative.");
        }
        const auto it = std::upper_bound(clip_ends_.begin(), clip_ends_.end(), time);
        if (it == clip_ends_.end()) {
            return std::nullopt;
        }
        const auto index = static_cast<std::size_t>(it - clip_ends_.begin());
        const auto clip_start = (index == 0) ? Timestamp::zero() : clip_ends_[index - 1];
        const auto clip_dur = clip_ends_[index] - clip_start;
        const auto local_time = time - clip_start;
        const auto& clip = clips_[index];

        const auto src_span = (clip.source_out - clip.source_in).count();
        const auto src_offset = std::clamp<Timestamp::rep>(
            static_cast<Timestamp::rep>(std::llround(static_cast<double>(local_time.count()) * clip.speed)),
            0,
            src_span);

        SequenceSample result;
        result.clip_id = clip.id;
        result.take_id = clip.take_id;
        result.camera_id = clip.camera_id;
        result.source_time = clip.source_in + Timestamp{src_offset};
        result.clip_index = index;
        result.clip_local_time = local_time;
        result.clip_duration = clip_dur;
        result.opacity = clip.opacity;
        result.volume = clip.volume;
        result.muted = clip.muted;

        const Timestamp half_dur{std::max<Timestamp::rep>(0, clip_dur.count() / 2)};
        const Timestamp in_dur = std::min(clip.transition_in.duration, half_dur);
        const Timestamp out_dur = std::min(clip.transition_out.duration, half_dur);

        if (clip.transition_in.type != TransitionType::none &&
            in_dur > Timestamp::zero() &&
            local_time < in_dur) {
            result.active_transition = clip.transition_in.type;
            result.transition_is_outgoing = false;
            result.transition_progress = std::clamp(
                static_cast<float>(static_cast<double>(local_time.count()) /
                                   static_cast<double>(in_dur.count())),
                0.0F,
                1.0F);
            if (index > 0 &&
                (clip.transition_in.type == TransitionType::cross_dissolve ||
                 clip.transition_in.type == TransitionType::wipe_left ||
                 clip.transition_in.type == TransitionType::wipe_right)) {
                const auto& prev = clips_[index - 1];
                const auto back = Timestamp{static_cast<Timestamp::rep>(
                    std::llround(static_cast<double>((in_dur - local_time).count()) * prev.speed))};
                result.blend_partner_take_id = prev.take_id;
                result.blend_partner_camera_id = prev.camera_id;
                result.blend_partner_source_time =
                    std::clamp(prev.source_out - back, prev.source_in, prev.source_out);
            }
        } else if (clip.transition_out.type != TransitionType::none &&
                   out_dur > Timestamp::zero() &&
                   local_time >= (clip_dur - out_dur)) {
            const Timestamp into_out = local_time - (clip_dur - out_dur);
            result.active_transition = clip.transition_out.type;
            result.transition_is_outgoing = true;
            result.transition_progress = std::clamp(
                static_cast<float>(static_cast<double>(into_out.count()) /
                                   static_cast<double>(out_dur.count())),
                0.0F,
                1.0F);
            if (index + 1 < clips_.size() &&
                (clip.transition_out.type == TransitionType::cross_dissolve ||
                 clip.transition_out.type == TransitionType::wipe_left ||
                 clip.transition_out.type == TransitionType::wipe_right)) {
                const auto& next = clips_[index + 1];
                const auto fwd = Timestamp{static_cast<Timestamp::rep>(
                    std::llround(static_cast<double>(into_out.count()) * next.speed))};
                result.blend_partner_take_id = next.take_id;
                result.blend_partner_camera_id = next.camera_id;
                result.blend_partner_source_time =
                    std::clamp(next.source_in + fwd, next.source_in, next.source_out);
            }
        }

        return result;
    }

    std::size_t EditSequence::index_of(const std::string& id) const
    {
        for (std::size_t index = 0; index < clips_.size(); ++index) {
            if (clips_[index].id == id) {
                return index;
            }
        }
        throw std::runtime_error("Clip occurrence does not exist: " + id);
    }

    void EditSequence::rebuild_index()
    {
        clip_ends_.clear();
        clip_ends_.reserve(clips_.size());
        Timestamp running{};
        for (const auto& clip : clips_) {
            running += clip_timeline_duration(clip);
            clip_ends_.push_back(running);
        }
        total_duration_ = running;
    }

    void save_sequence_project(const EditSequence& sequence, const std::filesystem::path& path)
    {
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path());
        }

        nlohmann::json clips_json = nlohmann::json::array();
        for (const auto& c : sequence.clips()) {
            clips_json.push_back({
                {"id", c.id},
                {"take_id", c.take_id},
                {"take_duration_us", c.take_duration.count()},
                {"source_in_us", c.source_in.count()},
                {"source_out_us", c.source_out.count()},
                {"camera_id", c.camera_id},
                {"label", c.label},
                {"speed", c.speed},
                {"opacity", c.opacity},
                {"volume", c.volume},
                {"muted", c.muted},
                {"transition_in_type", transition_type_label(c.transition_in.type)},
                {"transition_in_us", c.transition_in.duration.count()},
                {"transition_out_type", transition_type_label(c.transition_out.type)},
                {"transition_out_us", c.transition_out.duration.count()},
            });
        }
        const nlohmann::json root = {
            {"schema", 1},
            {"duration_us", sequence.duration().count()},
            {"clips", std::move(clips_json)},
        };
        const std::string text = root.dump(2) + "\n";

        const auto pid = std::to_string(GetCurrentProcessId());
        const auto tmp = path.parent_path() / (path.filename().string() + ".tmp-" + pid + "-" + random_hex_suffix());
        HANDLE hfile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hfile == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("Cannot open temporary project file for writing.");
        }
        DWORD write_err = ERROR_SUCCESS;
        std::size_t written_total = 0;
        while (written_total < text.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(text.size() - written_total, 1U << 20U));
            DWORD written = 0;
            if (!WriteFile(hfile, text.data() + written_total, chunk, &written, nullptr)) {
                write_err = GetLastError();
                break;
            }
            if (written == 0) {
                write_err = ERROR_WRITE_FAULT;
                break;
            }
            written_total += written;
        }
        if (write_err == ERROR_SUCCESS && !FlushFileBuffers(hfile)) {
            write_err = GetLastError();
        }
        if (!CloseHandle(hfile) && write_err == ERROR_SUCCESS) {
            write_err = GetLastError();
        }
        if (write_err != ERROR_SUCCESS) {
            DeleteFileW(tmp.c_str());
            throw std::runtime_error("Failed writing temporary project file (Windows error " + std::to_string(write_err) + ")");
        }
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD err = GetLastError();
            DeleteFileW(tmp.c_str());
            throw std::runtime_error("Failed atomic rename of project file (Windows error " + std::to_string(err) + ")");
        }
    }

    EditSequence load_sequence_project(const std::filesystem::path& path)
    {
        constexpr std::size_t kMaxProjectBytes = 2U * 1024U * 1024U;
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            throw std::runtime_error("Cannot open sequence project file.");
        }
        std::string raw(kMaxProjectBytes + 1U, '\0');
        in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
        if (in.bad()) {
            throw std::runtime_error("Cannot read sequence project file.");
        }
        raw.resize(static_cast<std::size_t>(in.gcount()));
        if (raw.size() > kMaxProjectBytes) {
            throw std::runtime_error("Sequence project file exceeds 2 MiB safety limit.");
        }
        const nlohmann::json root = nlohmann::json::parse(
            raw,
            [](int depth, nlohmann::json::parse_event_t, nlohmann::json&) {
                if (depth > 16) {
                    throw std::runtime_error("Sequence project JSON nesting is too deep.");
                }
                return true;
            });
        if (!root.is_object() || !root.contains("clips") || !root["clips"].is_array()) {
            throw std::runtime_error("Invalid sequence project JSON structure.");
        }
        EditSequence seq;
        for (const auto& item : root["clips"]) {
            EditClip clip;
            clip.id = item.at("id").get<std::string>();
            clip.take_id = item.at("take_id").get<std::string>();
            clip.take_duration = Timestamp{item.at("take_duration_us").get<Timestamp::rep>()};
            clip.source_in = Timestamp{item.at("source_in_us").get<Timestamp::rep>()};
            clip.source_out = Timestamp{item.at("source_out_us").get<Timestamp::rep>()};
            clip.camera_id = item.at("camera_id").get<std::string>();
            clip.label = item.value("label", "");
            clip.speed = item.value("speed", 1.0);
            clip.opacity = item.value("opacity", 1.0F);
            clip.volume = item.value("volume", 1.0F);
            clip.muted = item.value("muted", false);
            clip.transition_in.type = parse_transition_type(item.value("transition_in_type", "Cut"));
            clip.transition_in.duration = Timestamp{item.value("transition_in_us", Timestamp::rep{0})};
            clip.transition_out.type = parse_transition_type(item.value("transition_out_type", "Cut"));
            clip.transition_out.duration = Timestamp{item.value("transition_out_us", Timestamp::rep{0})};
            seq.append(std::move(clip));
        }
        return seq;
    }
} // namespace skyrim_cinema
