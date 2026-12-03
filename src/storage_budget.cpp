#include "skyrim_cinema/storage_budget.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <string_view>
#include <system_error>

namespace skyrim_cinema
{
    namespace
    {
        [[nodiscard]] bool has_wide_suffix(std::wstring_view name, std::wstring_view suffix) noexcept
        {
            return name.size() >= suffix.size() &&
                   name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        [[nodiscard]] bool is_take_artifact(const std::filesystem::path& path) noexcept
        {
            const std::filesystem::path fname = path.filename();
            const std::wstring_view name = fname.native();
            return has_wide_suffix(name, L".sctake.json") ||
                   has_wide_suffix(name, L".screplay") ||
                   has_wide_suffix(name, L".mp4") ||
                   has_wide_suffix(name, L".mkv");
        }

        [[nodiscard]] bool is_take_manifest(const std::filesystem::path& path) noexcept
        {
            const std::filesystem::path fname = path.filename();
            return has_wide_suffix(fname.native(), L".sctake.json");
        }
    } // namespace

    StorageStatus evaluate_storage_budget(
        std::uint64_t used_by_takes_bytes,
        std::size_t take_count,
        double max_storage_gb,
        std::uint64_t free_disk_bytes,
        double min_free_disk_gb,
        bool disk_query_ok) noexcept
    {
        try {
            StorageStatus status;
            status.used_by_takes_bytes = used_by_takes_bytes;
            status.take_count = take_count;
            const double safe_max_gb = std::isfinite(max_storage_gb) ? std::max(0.0, max_storage_gb) : 10.0;
            const double safe_min_gb = std::isfinite(min_free_disk_gb) ? std::max(0.0, min_free_disk_gb) : 2.0;
            status.cap_bytes = gb_to_bytes(safe_max_gb);
            status.free_disk_bytes = free_disk_bytes;
            status.reserve_bytes = gb_to_bytes(safe_min_gb);
            status.disk_query_ok = disk_query_ok;

        const std::uint64_t cap_remaining =
            (status.cap_bytes > used_by_takes_bytes) ? (status.cap_bytes - used_by_takes_bytes) : 0ULL;
        const std::uint64_t disk_remaining =
            disk_query_ok
                ? ((free_disk_bytes > status.reserve_bytes) ? (free_disk_bytes - status.reserve_bytes) : 0ULL)
                : 0ULL;

        status.remaining_budget_bytes = disk_query_ok ? std::min(cap_remaining, disk_remaining) : cap_remaining;

        if (status.cap_bytes > 0 && cap_remaining == 0) {
            status.health = StorageHealth::full;
            status.reason = "Take storage cap reached (" + format_bytes_human(used_by_takes_bytes) +
                            " / " + format_bytes_human(status.cap_bytes) + ").";
            return status;
        }
        if (disk_query_ok && disk_remaining == 0) {
            status.health = StorageHealth::full;
            status.reason = "Disk free space is at or below reserve (" +
                            format_bytes_human(free_disk_bytes) + " free, reserve " +
                            format_bytes_human(status.reserve_bytes) + ").";
            return status;
        }

        const bool cap_low = status.cap_bytes > 0 &&
                             (cap_remaining <= std::max<std::uint64_t>(status.cap_bytes / 10ULL, 100ULL * 1024ULL * 1024ULL));
        const bool disk_low = disk_query_ok &&
                              (disk_remaining <= std::max<std::uint64_t>(status.reserve_bytes / 2ULL, 256ULL * 1024ULL * 1024ULL));

        if (!disk_query_ok) {
            status.health = StorageHealth::low;
            status.reason = "Free disk space check unavailable; enforcing cap only.";
            return status;
        }
        if (cap_low || disk_low) {
            status.health = StorageHealth::low;
            status.reason = "Low remaining recording storage (" +
                            format_bytes_human(status.remaining_budget_bytes) + " available).";
            return status;
        }

            status.health = StorageHealth::ok;
            status.reason = "Storage ready (" + format_bytes_human(status.remaining_budget_bytes) + " available).";
            return status;
        } catch (...) {
            StorageStatus fallback;
            fallback.health = StorageHealth::low;
            fallback.disk_query_ok = false;
            fallback.reason = "Storage evaluation error.";
            return fallback;
        }
    }

    StorageStatus query_live_storage_status(
        const std::filesystem::path& takes_dir,
        double max_storage_gb,
        double min_free_disk_gb) noexcept
    {
        try {
            std::uint64_t used_bytes = 0;
            std::size_t take_count = 0;
            std::error_code ec;

            if (!takes_dir.empty() && std::filesystem::exists(takes_dir, ec) && !ec) {
                for (const auto& entry : std::filesystem::directory_iterator(takes_dir, ec)) {
                    if (ec) {
                        break;
                    }
                    if (!entry.is_regular_file(ec) || ec) {
                        continue;
                    }
                    if (is_take_artifact(entry.path())) {
                        const auto fsize = entry.file_size(ec);
                        if (!ec) {
                            used_bytes += static_cast<std::uint64_t>(fsize);
                        }
                        if (is_take_manifest(entry.path())) {
                            ++take_count;
                        }
                    }
                }
            }

            std::filesystem::path probe_path = takes_dir;
            if (probe_path.empty()) {
                probe_path = std::filesystem::current_path(ec);
            }
            while (!probe_path.empty() && !std::filesystem::exists(probe_path, ec)) {
                const auto parent = probe_path.parent_path();
                if (parent == probe_path) {
                    break;
                }
                probe_path = parent;
            }

            std::uint64_t free_bytes = 0;
            bool disk_ok = false;
            if (!probe_path.empty()) {
                const auto sp = std::filesystem::space(probe_path, ec);
                if (!ec) {
                    free_bytes = static_cast<std::uint64_t>(sp.available);
                    disk_ok = true;
                }
            }

            return evaluate_storage_budget(
                used_bytes, take_count, max_storage_gb, free_bytes, min_free_disk_gb, disk_ok);
        } catch (...) {
            StorageStatus fallback;
            fallback.health = StorageHealth::low;
            fallback.disk_query_ok = false;
            fallback.reason = "Live storage query error.";
            return fallback;
        }
    }

    std::string format_bytes_human(std::uint64_t bytes)
    {
        static constexpr std::array<const char*, 5> kUnits = {"B", "KiB", "MiB", "GiB", "TiB"};
        double value = static_cast<double>(bytes);
        std::size_t unit = 0;
        while (value >= 1024.0 && unit + 1 < kUnits.size()) {
            value /= 1024.0;
            ++unit;
        }
        char buf[64]{};
        if (unit == 0) {
            std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
        } else if (unit <= 2) {
            std::snprintf(buf, sizeof(buf), "%.1f %s", value, kUnits[unit]);
        } else {
            std::snprintf(buf, sizeof(buf), "%.2f %s", value, kUnits[unit]);
        }
        return std::string{buf};
    }

    const char* storage_health_label(StorageHealth health) noexcept
    {
        switch (health) {
        case StorageHealth::ok:
            return "OK";
        case StorageHealth::low:
            return "LOW STORAGE";
        case StorageHealth::full:
            return "STORAGE FULL";
        }
        return "UNKNOWN";
    }

    bool is_reparse_point(const std::filesystem::path& p) noexcept
    {
        std::error_code ec;
        const auto st = std::filesystem::symlink_status(p, ec);
        if (st.type() == std::filesystem::file_type::not_found) {
            return false;
        }
        if (ec) {
            return true;
        }
        return st.type() == std::filesystem::file_type::symlink ||
               st.type() == std::filesystem::file_type::junction;
    }

    bool is_contained_path(
        const std::filesystem::path& base_dir,
        const std::filesystem::path& candidate,
        bool require_regular_file,
        bool require_directory) noexcept
    {
        if (base_dir.empty() || candidate.empty() || is_reparse_point(candidate)) {
            return false;
        }
        std::error_code ec;
        std::filesystem::path canon_base = std::filesystem::weakly_canonical(base_dir, ec);
        if (ec || canon_base.empty()) {
            return false;
        }
        while (canon_base.filename().empty() && canon_base.has_parent_path() &&
               canon_base != canon_base.parent_path()) {
            canon_base = canon_base.parent_path();
        }
        const std::filesystem::path canon_cand = std::filesystem::weakly_canonical(candidate, ec);
        if (ec || canon_cand.empty()) {
            return false;
        }
        auto b_it = canon_base.begin();
        auto c_it = canon_cand.begin();
        for (; b_it != canon_base.end(); ++b_it, ++c_it) {
            if (b_it->empty()) {
                break;
            }
            if (c_it == canon_cand.end() ||
                _wcsicmp(b_it->c_str(), c_it->c_str()) != 0) {
                return false;
            }
        }
        if (c_it == canon_cand.end() || c_it->empty()) {
            return false;
        }
        if (require_regular_file) {
            return std::filesystem::is_regular_file(canon_cand, ec) && !ec;
        }
        if (require_directory) {
            return std::filesystem::is_directory(canon_cand, ec) && !ec;
        }
        return true;
    }

    bool is_safe_local_shell_path(const std::filesystem::path& p) noexcept
    {
        if (p.empty()) {
            return false;
        }
        const std::wstring& w = p.native();
        if (w.rfind(L"\\\\", 0) == 0 || w.find(L"://") != std::wstring::npos) {
            return false;
        }
        if (!p.has_root_name() && !p.is_relative()) {
            return false;
        }
        if (p.has_root_name()) {
            const std::wstring rn = p.root_name().native();
            if (rn.size() != 2 || rn[1] != L':' || !std::iswalpha(rn[0])) {
                return false;
            }
        }
        return !is_reparse_point(p);
    }
} // namespace skyrim_cinema
