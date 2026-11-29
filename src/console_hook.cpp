#include "console_hook.h"
#include "dx11_overlay.h"
#include "skyrim_cinema/scc_console.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>

namespace skyrim_cinema
{
    namespace
    {
        using AcceptFn = void (*)(RE::Console*, RE::FxDelegateHandler::CallbackProcessor*);

        std::atomic<bool> g_console_hook_installed{false};
        AcceptFn g_orig_accept{nullptr};
        RE::FxDelegateHandler::CallbackFn* g_orig_execute_command{nullptr};

        void hooked_execute_command(const RE::FxDelegateArgs& a_params)
        {
            bool handled = false;
            try {
                if (a_params.GetArgCount() >= 1 && a_params[0].IsString()) {
                    const char* raw_cmd = a_params[0].GetString();
                    if (raw_cmd != nullptr && is_scc_command_line(raw_cmd)) {
                        handled = true;
                        SKSE::log::trace("SCC console command received: '{}'.", raw_cmd);
                        const SccResult result = dispatch_scc_from_console(raw_cmd);
                        auto* console_log = RE::ConsoleLog::GetSingleton();
                        for (const auto& line : result.lines) {
                            SKSE::log::info("[scc] {}", line);
                            if (console_log != nullptr) {
                                console_log->Print("%s", line.c_str());
                            }
                        }
                    }
                }
            } catch (const std::exception& error) {
                SKSE::log::error("Exception in hooked_execute_command: {}", error.what());
            } catch (...) {
                SKSE::log::error("Unknown exception in hooked_execute_command.");
            }

            if (!handled && g_orig_execute_command != nullptr) {
                g_orig_execute_command(a_params);
            }
        }

        class SccCallbackProcessor final : public RE::FxDelegateHandler::CallbackProcessor
        {
        public:
            explicit SccCallbackProcessor(RE::FxDelegateHandler::CallbackProcessor* inner) noexcept
                : inner_(inner)
            {
            }

            void Process(
                const RE::GString& a_methodName,
                RE::FxDelegateHandler::CallbackFn* a_method) override
            {
                if (inner_ == nullptr) {
                    return;
                }
                const char* name = a_methodName.c_str();
                SKSE::log::trace("Console::Accept CallbackProcessor::Process('{}', {:p}).",
                                 name != nullptr ? name : "<null>",
                                 reinterpret_cast<const void*>(a_method));
                if (name != nullptr && std::strcmp(name, "ExecuteCommand") == 0 && a_method != nullptr) {
                    g_orig_execute_command = a_method;
                    inner_->Process(a_methodName, &hooked_execute_command);
                    return;
                }
                inner_->Process(a_methodName, a_method);
            }

        private:
            RE::FxDelegateHandler::CallbackProcessor* inner_;
        };

        void hooked_accept(
            RE::Console* a_this,
            RE::FxDelegateHandler::CallbackProcessor* a_processor)
        {
            if (g_orig_accept == nullptr) {
                return;
            }
            if (a_processor == nullptr) {
                g_orig_accept(a_this, a_processor);
                return;
            }
            SccCallbackProcessor wrapper{a_processor};
            g_orig_accept(a_this, &wrapper);
        }
    } // namespace

    bool install_console_hook() noexcept
    {
        if (g_console_hook_installed.load()) {
            return true;
        }
        try {
            REL::Relocation<std::uintptr_t> console_vtbl{RE::VTABLE_Console[0]};
            const auto orig = console_vtbl.write_vfunc(1, &hooked_accept);
            if (orig == 0) {
                SKSE::log::error("Failed to patch Console::Accept vtable slot 1.");
                return false;
            }
            g_orig_accept = reinterpret_cast<AcceptFn>(orig);
            g_console_hook_installed.store(true);
            SKSE::log::info(
                "Console SCC hook installed (VTABLE_Console[0][1], orig Accept={:p}). Type 'scchelp' in console.",
                reinterpret_cast<const void*>(g_orig_accept));
            return true;
        } catch (const std::exception& error) {
            SKSE::log::error("Console hook install failed: {}", error.what());
            return false;
        } catch (...) {
            SKSE::log::error("Console hook install failed with unknown exception.");
            return false;
        }
    }
} // namespace skyrim_cinema
