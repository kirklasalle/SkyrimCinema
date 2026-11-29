#include "skyrim_cinema/camera_profiles.h"

#include <nlohmann/json.hpp>
#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string_view>

namespace skyrim_cinema
{
    namespace
    {
        using Json = nlohmann::json;

        void check(bool valid, std::string_view message)
        {
            if (!valid) {
                throw std::runtime_error(std::string{message});
            }
        }

        std::string path_to_utf8(const std::filesystem::path& path)
        {
            const auto& wide = path.native();
            if (wide.empty()) {
                return {};
            }
            const int needed = WideCharToMultiByte(
                CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
            if (needed <= 0) {
                return "<unrepresentable-path>";
            }
            std::string utf8(static_cast<std::size_t>(needed), '\0');
            WideCharToMultiByte(
                CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), needed, nullptr, nullptr);
            return utf8;
        }

        bool is_valid_utf8(std::string_view text) noexcept
        {
            std::size_t index = 0;
            while (index < text.size()) {
                const auto b0 = static_cast<unsigned char>(text[index]);
                if (b0 <= 0x7F) {
                    ++index;
                    continue;
                }
                if (b0 >= 0xC2 && b0 <= 0xDF) {
                    if (index + 1 >= text.size()) {
                        return false;
                    }
                    const auto b1 = static_cast<unsigned char>(text[index + 1]);
                    if ((b1 & 0xC0) != 0x80) {
                        return false;
                    }
                    index += 2;
                    continue;
                }
                if (b0 >= 0xE0 && b0 <= 0xEF) {
                    if (index + 2 >= text.size()) {
                        return false;
                    }
                    const auto b1 = static_cast<unsigned char>(text[index + 1]);
                    const auto b2 = static_cast<unsigned char>(text[index + 2]);
                    if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) {
                        return false;
                    }
                    if (b0 == 0xE0 && b1 < 0xA0) {
                        return false;
                    }
                    if (b0 == 0xED && b1 >= 0xA0) {
                        return false;
                    }
                    index += 3;
                    continue;
                }
                if (b0 >= 0xF0 && b0 <= 0xF4) {
                    if (index + 3 >= text.size()) {
                        return false;
                    }
                    const auto b1 = static_cast<unsigned char>(text[index + 1]);
                    const auto b2 = static_cast<unsigned char>(text[index + 2]);
                    const auto b3 = static_cast<unsigned char>(text[index + 3]);
                    if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) {
                        return false;
                    }
                    if (b0 == 0xF0 && b1 < 0x90) {
                        return false;
                    }
                    if (b0 == 0xF4 && b1 > 0x8F) {
                        return false;
                    }
                    index += 4;
                    continue;
                }
                return false;
            }
            return true;
        }

        bool has_only_safe_text(std::string_view text, bool allow_newlines) noexcept
        {
            if (!is_valid_utf8(text)) {
                return false;
            }
            bool has_non_space = false;
            for (const char raw : text) {
                const auto ch = static_cast<unsigned char>(raw);
                if (ch == 0x7F) {
                    return false;
                }
                if (ch < 0x20) {
                    if (!allow_newlines || (ch != '\n' && ch != '\t')) {
                        return false;
                    }
                }
                if (ch != ' ' && ch != '\t' && ch != '\n') {
                    has_non_space = true;
                }
            }
            return allow_newlines || has_non_space;
        }

        bool bounded(const Vector3& value, float limit) noexcept
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) &&
                   std::abs(value.x) <= limit && std::abs(value.y) <= limit && std::abs(value.z) <= limit;
        }

        void keys(const Json& object, std::initializer_list<std::string_view> expected)
        {
            check(object.is_object(), "Expected a JSON object.");
            check(object.size() == expected.size(), "Missing or unknown profile field.");
            for (const auto key : expected) {
                check(object.contains(std::string{key}), "Missing profile field.");
            }
        }

        float bounded_float(const Json& value, double min_val, double max_val, std::string_view message)
        {
            check(value.is_number(), message);
            const double numeric = value.get<double>();
            check(std::isfinite(numeric) && numeric >= min_val && numeric <= max_val, message);
            return static_cast<float>(numeric);
        }

        Vector3 vector(const Json& object, double limit, std::string_view range_message)
        {
            check(object.is_array() && object.size() == 3, "A transform must contain three numbers.");
            return {
                bounded_float(object[0], -limit, limit, range_message),
                bounded_float(object[1], -limit, limit, range_message),
                bounded_float(object[2], -limit, limit, range_message)};
        }

        bool same_vector(const Vector3& lhs, const Vector3& rhs) noexcept
        {
            return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
        }

        bool same_rig(const CameraRig& lhs, const CameraRig& rhs) noexcept
        {
            return lhs.id == rhs.id &&
                   lhs.role == rhs.role &&
                   lhs.anchor == rhs.anchor &&
                   same_vector(lhs.offset, rhs.offset) &&
                   same_vector(lhs.rotation_degrees, rhs.rotation_degrees) &&
                   lhs.fov_degrees == rhs.fov_degrees &&
                   lhs.motion == rhs.motion;
        }

        bool same_profile(const CameraProfile& lhs, const CameraProfile& rhs) noexcept
        {
            if (lhs.id != rhs.id || lhs.name != rhs.name || lhs.notes != rhs.notes ||
                lhs.builtin != rhs.builtin || lhs.rigs.size() != rhs.rigs.size()) {
                return false;
            }
            for (std::size_t index = 0; index < lhs.rigs.size(); ++index) {
                if (!same_rig(lhs.rigs[index], rhs.rigs[index])) {
                    return false;
                }
            }
            return true;
        }

        Json document(const CameraProfile& profile)
        {
            Json rigs = Json::array();
            for (const auto& item : profile.rigs) {
                rigs.push_back({{"id", item.id}, {"role", item.role}, {"anchor", item.anchor},
                    {"offset", {item.offset.x, item.offset.y, item.offset.z}},
                    {"rotation_degrees", {item.rotation_degrees.x, item.rotation_degrees.y, item.rotation_degrees.z}},
                    {"fov_degrees", item.fov_degrees}, {"motion", item.motion}});
            }
            return {{"schema_version", 1}, {"units", "skyrim_game_units"},
                {"rotation_units", "degrees"}, {"id", profile.id}, {"name", profile.name},
                {"notes", profile.notes}, {"builtin", profile.builtin}, {"rigs", rigs}};
        }

        void io_error(std::string_view operation, const std::filesystem::path& path, DWORD code)
        {
            throw std::runtime_error(
                std::string{operation} + ": " + path_to_utf8(path) + " (Windows error " +
                std::to_string(code) + ")");
        }

        std::string random_hex_u64()
        {
            std::uint64_t value = 0;
            const auto status = BCryptGenRandom(
                nullptr,
                reinterpret_cast<PUCHAR>(&value),
                static_cast<ULONG>(sizeof(value)),
                BCRYPT_USE_SYSTEM_PREFERRED_RNG);
            if (status != 0) {
                throw std::runtime_error("Cannot generate secure temporary filename.");
            }
            static constexpr char kHex[] = "0123456789abcdef";
            std::string hex(16, '0');
            for (std::size_t index = 0; index < 16; ++index) {
                hex[15 - index] = kHex[(value >> (index * 4)) & 0xF];
            }
            return hex;
        }

        void atomic_write(const std::filesystem::path& path, const std::string& contents, SaveMode mode)
        {
            std::filesystem::path temporary;
            HANDLE file = INVALID_HANDLE_VALUE;
            const auto pid = std::to_string(GetCurrentProcessId());
            for (int attempt = 0; attempt < 16; ++attempt) {
                temporary = path;
                temporary += ".tmp-" + pid + "-" + random_hex_u64();
                file = CreateFileW(
                    temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE) {
                    break;
                }
                const DWORD err = GetLastError();
                if (err != ERROR_FILE_EXISTS) {
                    io_error("Cannot create temporary profile", temporary, err);
                }
            }
            if (file == INVALID_HANDLE_VALUE) {
                io_error("Cannot create unique temporary profile", path, ERROR_FILE_EXISTS);
            }

            DWORD error = ERROR_SUCCESS;
            std::size_t total_written = 0;
            while (total_written < contents.size()) {
                const auto remaining = contents.size() - total_written;
                const auto chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1U << 20U));
                DWORD written = 0;
                if (!WriteFile(file, contents.data() + total_written, chunk, &written, nullptr)) {
                    error = GetLastError();
                    break;
                }
                if (written == 0) {
                    error = ERROR_WRITE_FAULT;
                    break;
                }
                total_written += written;
            }
            if (error == ERROR_SUCCESS && !FlushFileBuffers(file)) {
                error = GetLastError();
            }
            if (!CloseHandle(file) && error == ERROR_SUCCESS) {
                error = GetLastError();
            }
            if (error == ERROR_SUCCESS) {
                const DWORD move_flags =
                    MOVEFILE_WRITE_THROUGH |
                    (mode == SaveMode::replace_existing ? MOVEFILE_REPLACE_EXISTING : 0U);
                if (!MoveFileExW(temporary.c_str(), path.c_str(), move_flags)) {
                    error = GetLastError();
                }
            }
            if (error != ERROR_SUCCESS) {
                if (!DeleteFileW(temporary.c_str())) {
                    OutputDebugStringA("[SkyrimCinema] Failed to clean up a temporary profile file.\n");
                }
                io_error("Cannot save profile", path, error);
            }
        }

        CameraRig rig(std::string id, std::string role, Vector3 offset,
                      float fov, std::string motion = "fixed", std::string anchor = "scene_origin")
        {
            CameraRig result;
            result.id = std::move(id);
            result.role = std::move(role);
            result.offset = offset;
            result.fov_degrees = fov;
            result.motion = std::move(motion);
            result.anchor = std::move(anchor);
            return result;
        }

        const std::vector<CameraProfile>& cached_builtins()
        {
            static const std::string note =
                "Starting layout only. Offsets use Skyrim game units relative to the selected anchor; "
                "preview and adjust framing. Camera rendering and motion are not implemented yet.";
            static const std::vector<CameraProfile> kBuiltins{
                {"dialogue", "Dialogue coverage", note, true, {
                    rig("wide", "Wide two-shot", {0, -400, 160}, 70),
                    rig("speaker-a", "Speaker A close-up", {100, -160, 140}, 40, "fixed", "actor_a"),
                    rig("speaker-b", "Speaker B close-up", {-100, -160, 140}, 40, "fixed", "actor_b"),
                    rig("shoulder", "Over-shoulder", {50, -100, 140}, 55, "fixed", "actor_a")}},
                {"action", "Action coverage", note, true, {
                    rig("master", "Wide master", {0, -700, 240}, 80),
                    rig("player", "Player medium", {200, -300, 140}, 60, "fixed", "player"),
                    rig("opponent", "Opponent medium", {-200, -300, 140}, 60, "fixed", "actor_b"),
                    rig("overview", "Elevated overview", {0, -400, 600}, 75)}},
                {"exploration", "Exploration", note, true, {
                    rig("rear", "Rear follow", {0, -350, 160}, 65, "follow", "player"),
                    rig("side", "Side tracking", {300, 0, 140}, 60, "follow", "player"),
                    rig("low", "Low-angle detail", {100, -150, 40}, 45, "fixed", "player"),
                    rig("wide", "Establishing wide", {0, -800, 350}, 80)}},
                {"landscape", "Landscape / establishing", note, true, {
                    rig("wide", "Wide fixed", {0, -800, 250}, 85),
                    rig("elevated", "Elevated fixed", {0, -500, 700}, 75),
                    rig("dolly", "Slow dolly", {0, -400, 180}, 65, "dolly"),
                    rig("detail", "Detail framing", {100, -150, 80}, 40)}},
                {"showcase", "Character showcase", note, true, {
                    rig("portrait", "Front portrait", {0, 160, 140}, 35, "fixed", "actor_a"),
                    rig("three-quarter", "Three-quarter", {150, 150, 130}, 45, "fixed", "actor_a"),
                    rig("full-body", "Full body", {0, 350, 100}, 55, "fixed", "actor_a"),
                    rig("orbit", "Orbit", {0, 300, 140}, 50, "orbit", "actor_a")}},
                {"interior", "Interior scene", note, true, {
                    rig("master", "Wide master", {0, -350, 150}, 75),
                    rig("reverse", "Reverse wide", {0, 350, 150}, 75),
                    rig("medium", "Subject medium", {100, -200, 140}, 50, "fixed", "actor_a"),
                    rig("insert", "Insert/detail", {0, -100, 70}, 35)}}
            };
            return kBuiltins;
        }
    }

    bool is_valid_identifier(std::string_view id) noexcept
    {
        return !id.empty() && id.size() <= 64 &&
            std::all_of(id.begin(), id.end(), [](char value) {
                return (value >= 'a' && value <= 'z') ||
                       (value >= '0' && value <= '9') || value == '-' || value == '_';
            });
    }

    void validate_profile(const CameraProfile& profile)
    {
        check(is_valid_identifier(profile.id),
              "Profile ID must use 1-64 lowercase letters, digits, hyphens or underscores.");
        check(!profile.name.empty() && profile.name.size() <= 128 && has_only_safe_text(profile.name, false),
              "Profile name must contain 1-128 safe UTF-8 bytes without control characters.");
        check(profile.notes.size() <= 4096 && has_only_safe_text(profile.notes, true),
              "Profile notes must be valid UTF-8 up to 4096 bytes without unsafe control characters.");
        check(profile.rigs.size() >= 2 && profile.rigs.size() <= kMaxProfileRigs,
              "A profile must contain two through four camera rigs.");
        const auto& builtins = cached_builtins();
        const auto builtin = std::find_if(builtins.begin(), builtins.end(), [&profile](const CameraProfile& item) {
            return item.id == profile.id;
        });
        check(profile.builtin == (builtin != builtins.end()), "Built-in IDs are reserved; use a custom ID.");
        std::set<std::string> ids;
        for (const auto& item : profile.rigs) {
            check(is_valid_identifier(item.id), "Invalid camera rig ID.");
            check(ids.insert(item.id).second, "Duplicate camera rig ID.");
            check(!item.role.empty() && item.role.size() <= 128 && has_only_safe_text(item.role, false),
                  "Invalid camera role.");
            check(item.anchor == "scene_origin" || item.anchor == "player" ||
                      item.anchor == "actor_a" || item.anchor == "actor_b",
                  "Unsupported camera anchor.");
            check(item.motion == "fixed" || item.motion == "follow" ||
                      item.motion == "dolly" || item.motion == "orbit",
                  "Unsupported camera motion.");
            check(bounded(item.offset, kMaxProfileOffsetUnits),
                  "Camera offset must be finite and within [-1000000, 1000000] game units.");
            check(bounded(item.rotation_degrees, kMaxProfileRotationDegrees),
                  "Camera rotation must be finite and within [-360, 360] degrees.");
            check(std::isfinite(item.fov_degrees) && item.fov_degrees >= 1.0F && item.fov_degrees <= 179.0F,
                  "Camera FOV must be between 1 and 179 degrees.");
        }
        if (profile.builtin) {
            check(same_profile(profile, *builtin),
                  "Built-in profiles are immutable; create a custom copy.");
        }
    }

    std::vector<CameraProfile> builtin_profiles()
    {
        return cached_builtins();
    }

    CameraProfile custom_copy(const CameraProfile& source, std::string id, std::string name)
    {
        validate_profile(source);
        auto result = source;
        result.id = std::move(id);
        result.name = std::move(name);
        result.builtin = false;
        validate_profile(result);
        return result;
    }

    CameraProfile load_profile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        check(file.is_open(), "Cannot open profile file: " + path_to_utf8(path));
        std::string text(kMaxProfileBytes + 1, '\0');
        file.read(text.data(), static_cast<std::streamsize>(text.size()));
        check(!file.bad(), "Cannot read profile file: " + path_to_utf8(path));
        text.resize(static_cast<std::size_t>(file.gcount()));
        check(text.size() <= kMaxProfileBytes, "Profile file exceeds 1 MiB.");
        try {
            // Per-object key sets also reject duplicate members instead of silently overwriting them.
            std::vector<std::set<std::string>> stack;
            auto parsed = Json::parse(text, [&stack](int depth, Json::parse_event_t event, Json& value) {
                check(depth <= 16, "Profile nesting is too deep.");
                if (event == Json::parse_event_t::object_start) {
                    stack.emplace_back();
                } else if (event == Json::parse_event_t::key) {
                    check(stack.back().insert(value.get<std::string>()).second, "Duplicate JSON field.");
                } else if (event == Json::parse_event_t::object_end) {
                    stack.pop_back();
                }
                return true;
            });
            keys(parsed, {"schema_version", "units", "rotation_units", "id", "name", "notes", "builtin", "rigs"});
            check(parsed.at("schema_version").is_number_integer() &&
                      parsed.at("schema_version") == 1, "Unsupported profile schema.");
            check(parsed.at("units") == "skyrim_game_units" && parsed.at("rotation_units") == "degrees",
                  "Unsupported profile coordinate units.");
            check(parsed.at("rigs").is_array(), "Profile rigs must be an array.");
            CameraProfile result{
                parsed.at("id").get<std::string>(),
                parsed.at("name").get<std::string>(),
                parsed.at("notes").get<std::string>(),
                parsed.at("builtin").get<bool>(), {}};
            for (const auto& item : parsed.at("rigs")) {
                keys(item, {"id", "role", "anchor", "offset", "rotation_degrees", "fov_degrees", "motion"});
                result.rigs.push_back({
                    item.at("id").get<std::string>(),
                    item.at("role").get<std::string>(),
                    item.at("anchor").get<std::string>(),
                    vector(item.at("offset"), kMaxProfileOffsetUnits,
                           "Camera offset must be finite and within [-1000000, 1000000] game units."),
                    vector(item.at("rotation_degrees"), kMaxProfileRotationDegrees,
                           "Camera rotation must be finite and within [-360, 360] degrees."),
                    bounded_float(item.at("fov_degrees"), 1.0, 179.0,
                                  "Camera FOV must be between 1 and 179 degrees."),
                    item.at("motion").get<std::string>()});
            }
            validate_profile(result);
            return result;
        } catch (const Json::exception& error) {
            throw std::runtime_error("Invalid profile JSON: " + std::string{error.what()});
        }
    }

    void save_profile(const CameraProfile& profile, const std::filesystem::path& path, SaveMode mode)
    {
        validate_profile(profile);
        std::string text;
        try {
            text = document(profile).dump(2) + "\n";
        } catch (const Json::exception& error) {
            throw std::runtime_error("Cannot serialize profile JSON: " + std::string{error.what()});
        }
        check(text.size() <= kMaxProfileBytes, "Serialized profile exceeds 1 MiB.");
        atomic_write(path, text, mode);
    }
}
