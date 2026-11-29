#pragma once

namespace skyrim_cinema
{
    /// Installs a non-destructive `RE::Console::Accept` vtable hook that intercepts only
    /// `scc*` console commands and passes all vanilla/mod commands cleanly downstream.
    [[nodiscard]] bool install_console_hook() noexcept;
} // namespace skyrim_cinema
