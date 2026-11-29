#pragma once

#include "skyrim_cinema/replay_buffer.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace skyrim_cinema
{
    struct CameraRig
    {
        std::string id;
        std::string role;
        std::string anchor{"scene_origin"};
        Vector3 offset{};
        Vector3 rotation_degrees{};
        float fov_degrees{60.0F};
        std::string motion{"fixed"};
    };

    struct CameraProfile
    {
        std::string id;
        std::string name;
        std::string notes;
        bool builtin{};
        std::vector<CameraRig> rigs;
    };

    enum class SaveMode
    {
        replace_existing,
        create_new
    };

    inline constexpr std::size_t kMaxProfileBytes = 1024 * 1024;
    inline constexpr std::size_t kMaxProfileRigs = 4;
    inline constexpr float kMaxProfileOffsetUnits = 1'000'000.0F;
    inline constexpr float kMaxProfileRotationDegrees = 360.0F;

    [[nodiscard]] bool is_valid_identifier(std::string_view id) noexcept;

    // Library failures throw descriptive runtime_error; no invalid profile is returned.
    void validate_profile(const CameraProfile& profile);
    [[nodiscard]] std::vector<CameraProfile> builtin_profiles();
    [[nodiscard]] CameraProfile custom_copy(
        const CameraProfile& source, std::string id, std::string name);
    [[nodiscard]] CameraProfile load_profile(const std::filesystem::path& path);
    void save_profile(
        const CameraProfile& profile,
        const std::filesystem::path& path,
        SaveMode mode = SaveMode::replace_existing);
}
