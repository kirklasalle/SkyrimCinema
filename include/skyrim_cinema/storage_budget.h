#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace skyrim_cinema
{
    enum class StorageHealth : std::uint8_t
    {
        ok = 0,
        low = 1,
        full = 2,
    };

    struct StorageStatus
    {
        StorageHealth health{StorageHealth::ok};
        std::uint64_t used_by_takes_bytes{0};
        std::uint64_t cap_bytes{0};
        std::uint64_t free_disk_bytes{0};
        std::uint64_t reserve_bytes{0};
        std::uint64_t remaining_budget_bytes{0};
        std::size_t take_count{0};
        bool disk_query_ok{true};
        std::string reason{};
    };

    [[nodiscard]] constexpr std::uint64_t gb_to_bytes(double gb) noexcept
    {
        if (gb <= 0.0) {
            return 0ULL;
        }
        return static_cast<std::uint64_t>(gb * 1024.0 * 1024.0 * 1024.0);
    }

    /// Evaluates storage budget against cap and disk reserve without touching the filesystem.
    [[nodiscard]] StorageStatus evaluate_storage_budget(
        std::uint64_t used_by_takes_bytes,
        std::size_t take_count,
        double max_storage_gb,
        std::uint64_t free_disk_bytes,
        double min_free_disk_gb,
        bool disk_query_ok = true) noexcept;

    /// Scans `takes_dir` for Skyrim Cinema artifacts (`.sctake.json`, `.screplay`, `.mp4`, `.mkv`)
    /// and queries Win32/std::filesystem free disk space on the target volume.
    [[nodiscard]] StorageStatus query_live_storage_status(
        const std::filesystem::path& takes_dir,
        double max_storage_gb,
        double min_free_disk_gb) noexcept;

    /// Formats a byte count cleanly (`0 B`, `512 B`, `14.2 MiB`, `2.50 GiB`).
    [[nodiscard]] std::string format_bytes_human(std::uint64_t bytes);

    /// Short uppercase badge text for UI and HUD (`OK`, `LOW STORAGE`, `STORAGE FULL`).
    [[nodiscard]] const char* storage_health_label(StorageHealth health) noexcept;
} // namespace skyrim_cinema
