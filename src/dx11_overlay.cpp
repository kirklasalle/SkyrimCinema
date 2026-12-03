#include "dx11_overlay.h"
#include "director_ui.h"
#include "skyrim_cinema/dev_scenario.h"
#include "skyrim_cinema/key_conflicts.h"
#include "skyrim_scene_bridge.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2
#endif
#include <Windows.h>
#include <Psapi.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <vector>

namespace skyrim_cinema {
namespace {
using PresentFn = HRESULT(STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE *)(
    IDXGISwapChain1 *, UINT, UINT, const DXGI_PRESENT_PARAMETERS *);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT,
                                                     UINT, UINT, DXGI_FORMAT,
                                                     UINT);

std::mutex g_overlay_mutex;
std::mutex g_char_mutex;
std::vector<ImWchar> g_pending_chars;
std::atomic<int> g_pending_wheel_y{0};
std::atomic<int> g_pending_wheel_x{0};

std::atomic<bool> g_installed{false};
std::atomic<bool> g_shutdown_done{false};
std::atomic<bool> g_panel_open{false};
std::atomic<bool> g_operator_mode{false};
std::atomic<bool> g_skyrim_kbm_blocked{false};
std::atomic<bool> g_logged_first_wndproc{false};
std::atomic<bool> g_logged_first_present{false};
std::atomic<bool> g_logged_first_panel_render{false};
std::atomic<bool> g_logged_first_mouse_click{false};
std::atomic<bool> g_logged_first_text_char{false};
std::atomic<bool> g_game_loaded_notified{false};
std::atomic<std::int64_t> g_last_toggle_ms{0};
std::atomic<std::int64_t> g_last_op_toggle_ms{0};

HWND g_hwnd{nullptr};
bool g_hwnd_is_unicode{false};
std::atomic<WNDPROC> g_orig_wndproc{nullptr};
std::atomic<PresentFn> g_orig_present{nullptr};
std::atomic<Present1Fn> g_orig_present1{nullptr};
std::atomic<ResizeBuffersFn> g_orig_resize_buffers{nullptr};

POINT g_prev_op_cursor{};
bool g_have_op_cursor{false};

void **g_swapchain_vtable{nullptr};
void **g_swapchain1_vtable{nullptr};

ID3D11Device *g_device{nullptr};
ID3D11DeviceContext *g_context{nullptr};
ID3D11RenderTargetView *g_main_rtv{nullptr};
UINT g_backbuffer_width{0};
UINT g_backbuffer_height{0};
bool g_imgui_initialized{false};
ImGuiContext *g_imgui_ctx{nullptr};
bool g_imgui_focused{false};
double g_vram_poll_accum{0.0};
bool g_preview_was_active{false};

std::array<bool, 256> g_prev_vk_down{};
std::array<bool, 3> g_prev_mouse_down{};
std::array<double, 256> g_key_hold_sec{};
std::array<double, 256> g_key_repeat_accum{};

std::chrono::steady_clock::time_point g_last_frame{};
std::chrono::steady_clock::time_point g_imgui_start{};

std::unique_ptr<DirectorUI> g_director_ui;
std::unique_ptr<SkyrimSceneBridge> g_scene_bridge;

struct VkToImGuiKey {
  std::uint8_t vk;
  ImGuiKey key;
};

constexpr VkToImGuiKey kNavKeys[] = {
    {VK_TAB, ImGuiKey_Tab},
    {VK_LEFT, ImGuiKey_LeftArrow},
    {VK_RIGHT, ImGuiKey_RightArrow},
    {VK_UP, ImGuiKey_UpArrow},
    {VK_DOWN, ImGuiKey_DownArrow},
    {VK_PRIOR, ImGuiKey_PageUp},
    {VK_NEXT, ImGuiKey_PageDown},
    {VK_HOME, ImGuiKey_Home},
    {VK_END, ImGuiKey_End},
    {VK_INSERT, ImGuiKey_Insert},
    {VK_DELETE, ImGuiKey_Delete},
    {VK_BACK, ImGuiKey_Backspace},
    {VK_SPACE, ImGuiKey_Space},
    {VK_RETURN, ImGuiKey_Enter},
    {VK_ESCAPE, ImGuiKey_Escape},
    {VK_LCONTROL, ImGuiKey_LeftCtrl},
    {VK_RCONTROL, ImGuiKey_RightCtrl},
    {VK_LSHIFT, ImGuiKey_LeftShift},
    {VK_RSHIFT, ImGuiKey_RightShift},
    {VK_LMENU, ImGuiKey_LeftAlt},
    {VK_RMENU, ImGuiKey_RightAlt},
    {VK_NUMPAD0, ImGuiKey_Keypad0},
    {VK_NUMPAD1, ImGuiKey_Keypad1},
    {VK_NUMPAD2, ImGuiKey_Keypad2},
    {VK_NUMPAD3, ImGuiKey_Keypad3},
    {VK_NUMPAD4, ImGuiKey_Keypad4},
    {VK_NUMPAD5, ImGuiKey_Keypad5},
    {VK_NUMPAD6, ImGuiKey_Keypad6},
    {VK_NUMPAD7, ImGuiKey_Keypad7},
    {VK_NUMPAD8, ImGuiKey_Keypad8},
    {VK_NUMPAD9, ImGuiKey_Keypad9},
    {VK_MULTIPLY, ImGuiKey_KeypadMultiply},
    {VK_ADD, ImGuiKey_KeypadAdd},
    {VK_SUBTRACT, ImGuiKey_KeypadSubtract},
    {VK_DECIMAL, ImGuiKey_KeypadDecimal},
    {VK_DIVIDE, ImGuiKey_KeypadDivide},
    {VK_OEM_1, ImGuiKey_Semicolon},
    {VK_OEM_PLUS, ImGuiKey_Equal},
    {VK_OEM_COMMA, ImGuiKey_Comma},
    {VK_OEM_MINUS, ImGuiKey_Minus},
    {VK_OEM_PERIOD, ImGuiKey_Period},
    {VK_OEM_2, ImGuiKey_Slash},
    {VK_OEM_3, ImGuiKey_GraveAccent},
    {VK_OEM_4, ImGuiKey_LeftBracket},
    {VK_OEM_5, ImGuiKey_Backslash},
    {VK_OEM_6, ImGuiKey_RightBracket},
    {VK_OEM_7, ImGuiKey_Apostrophe},
};

std::vector<GameKeyBinding> request_async_skyrim_control_map() {
  if (g_scene_bridge) {
    g_scene_bridge->request_controlmap_rescan(
        [](std::vector<GameKeyBinding> bindings) {
          std::lock_guard<std::mutex> lock(g_overlay_mutex);
          if (g_director_ui && !g_shutdown_done.load()) {
            g_director_ui->set_game_key_bindings(std::move(bindings));
          }
        });
  }
  return {};
}

void apply_charcoal_style() {
  ImGui::StyleColorsDark();
  ImGuiStyle &style = ImGui::GetStyle();
  style.WindowRounding = 5.0F;
  style.FrameRounding = 3.0F;
  style.GrabRounding = 3.0F;
  style.FrameBorderSize = 1.0F;
  style.Colors[ImGuiCol_WindowBg] = ImVec4(0.09F, 0.10F, 0.12F, 0.94F);
  style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.14F, 0.16F, 0.20F, 1.00F);
  style.Colors[ImGuiCol_Text] = ImVec4(0.93F, 0.91F, 0.86F, 1.00F);
  style.Colors[ImGuiCol_FrameBg] = ImVec4(0.15F, 0.19F, 0.26F, 0.92F);
  style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.22F, 0.29F, 0.40F, 1.00F);
  style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.27F, 0.37F, 0.52F, 1.00F);
  style.Colors[ImGuiCol_Border] = ImVec4(0.32F, 0.40F, 0.52F, 0.55F);
  style.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.30F, 0.55F, 0.85F, 0.65F);
  style.Colors[ImGuiCol_NavHighlight] = ImVec4(0.95F, 0.78F, 0.30F, 0.90F);
  style.Colors[ImGuiCol_Button] = ImVec4(0.22F, 0.25F, 0.30F, 1.00F);
  style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.31F, 0.36F, 0.44F, 1.00F);
  style.Colors[ImGuiCol_Header] = ImVec4(0.24F, 0.38F, 0.56F, 0.80F);
}

void release_render_target() noexcept {
  if (g_main_rtv != nullptr) {
    g_main_rtv->Release();
    g_main_rtv = nullptr;
  }
}

void shutdown_overlay_resources(bool unsubclass_hwnd) noexcept {
  const bool first_shutdown = !g_shutdown_done.exchange(true);
  g_panel_open.store(false);
  g_operator_mode.store(false);
  g_skyrim_kbm_blocked.store(false);
  g_have_op_cursor = false;
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (first_shutdown) {
      if (g_scene_bridge) {
        g_scene_bridge->release_camera_now();
        g_scene_bridge->set_ignore_keyboard_mouse_async(false);
      }
      if (g_director_ui) {
        g_director_ui->exit_operator_mode();
        g_director_ui->shutdown();
        g_director_ui.reset();
      }
      g_scene_bridge.reset();
      if (g_imgui_initialized) {
        ImGuiContext *prev_ctx = ImGui::GetCurrentContext();
        if (g_imgui_ctx != nullptr) {
          ImGui::SetCurrentContext(g_imgui_ctx);
        }
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext(g_imgui_ctx);
        if (prev_ctx != nullptr && prev_ctx != g_imgui_ctx) {
          ImGui::SetCurrentContext(prev_ctx);
        }
        g_imgui_ctx = nullptr;
        g_imgui_initialized = false;
      }
      release_render_target();
      if (g_context != nullptr) {
        g_context->Release();
        g_context = nullptr;
      }
      if (g_device != nullptr) {
        g_device->Release();
        g_device = nullptr;
      }
      SKSE::log::info("Director overlay & capture threads shut down cleanly before exit.");
    }
    WNDPROC orig_wp = g_orig_wndproc.load(std::memory_order_acquire);
    if (unsubclass_hwnd && g_hwnd != nullptr && orig_wp != nullptr) {
      if (g_hwnd_is_unicode) {
        SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(orig_wp));
      } else {
        SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(orig_wp));
      }
      g_hwnd = nullptr;
    }
  } catch (const std::exception &error) {
    SKSE::log::error("Exception during overlay shutdown: {}", error.what());
  } catch (...) {
    SKSE::log::error("Unknown exception during overlay shutdown.");
  }
}

void ensure_render_target(IDXGISwapChain *swap_chain) noexcept {
  if (g_main_rtv != nullptr || g_device == nullptr || swap_chain == nullptr) {
    return;
  }
  ID3D11Texture2D *back_buffer = nullptr;
  const HRESULT buf_hr = swap_chain->GetBuffer(
      0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&back_buffer));
  if (SUCCEEDED(buf_hr) && back_buffer != nullptr) {
    D3D11_TEXTURE2D_DESC tex_desc{};
    back_buffer->GetDesc(&tex_desc);
    g_backbuffer_width = tex_desc.Width;
    g_backbuffer_height = tex_desc.Height;
    const HRESULT rtv_hr =
        g_device->CreateRenderTargetView(back_buffer, nullptr, &g_main_rtv);
    back_buffer->Release();
    SKSE::log::trace(
        "Backbuffer RTV created: hr=0x{:08X}, size={}x{}, fmt={}, rtv={:p}.",
        static_cast<std::uint32_t>(rtv_hr), g_backbuffer_width,
        g_backbuffer_height, static_cast<unsigned int>(tex_desc.Format),
        static_cast<const void *>(g_main_rtv));
  } else {
    SKSE::log::error("IDXGISwapChain::GetBuffer(0) failed: hr=0x{:08X}.",
                     static_cast<std::uint32_t>(buf_hr));
  }
}

bool is_skyrim_typing_active() noexcept {
  return g_scene_bridge ? g_scene_bridge->is_typing_active() : false;
}

void perform_emergency_input_reset_locked(const char *source,
                                          bool close_panel) noexcept {
  g_operator_mode.store(false, std::memory_order_release);
  g_skyrim_kbm_blocked.store(false, std::memory_order_release);
  g_have_op_cursor = false;
  g_prev_vk_down.fill(false);
  g_prev_mouse_down.fill(false);
  g_key_hold_sec.fill(0.0);
  g_key_repeat_accum.fill(0.0);
  g_pending_wheel_y.store(0, std::memory_order_relaxed);
  g_pending_wheel_x.store(0, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> char_lock(g_char_mutex);
    g_pending_chars.clear();
  }
  ClipCursor(nullptr);
  if (g_director_ui) {
    g_director_ui->exit_live_cam_completely();
    if (close_panel) {
      g_panel_open.store(false, std::memory_order_release);
      g_director_ui->sync_panel_flag(false);
    }
    g_director_ui->notify_controls_reset_toast(source);
  } else if (close_panel) {
    g_panel_open.store(false, std::memory_order_release);
  }
  if (g_scene_bridge) {
    g_scene_bridge->force_reset_controls_and_camera_async(source);
  }
  SKSE::log::warn(
      "[InputReset] Emergency reset executed (source={}, close_panel={}).",
      source != nullptr ? source : "Manual", close_panel);
}

void sync_skyrim_input_block() noexcept {
  const bool typing_console = is_skyrim_typing_active();
  const bool want_block =
      g_panel_open.load(std::memory_order_acquire) ||
      (!typing_console &&
       (g_operator_mode.load(std::memory_order_acquire) ||
        (g_director_ui && g_director_ui->is_live_camera_blocking_enabled())));
  const bool was_blocked = g_skyrim_kbm_blocked.exchange(want_block);
  if (was_blocked != want_block && g_scene_bridge) {
    g_scene_bridge->set_ignore_keyboard_mouse_async(want_block);
  }
}

void set_panel_open(bool open, const char *source) noexcept {
  const bool was_open = g_panel_open.exchange(open);
  if (was_open == open) {
    return;
  }
  if (g_director_ui) {
    g_director_ui->sync_panel_flag(open);
  }
  if (open) {
    ClipCursor(nullptr);
    if (g_director_ui && g_director_ui->is_operator_mode_active()) {
      g_director_ui->exit_operator_mode();
    }
    g_operator_mode.store(false, std::memory_order_release);
    g_have_op_cursor = false;
  } else {
    {
      std::lock_guard<std::mutex> char_lock(g_char_mutex);
      g_pending_chars.clear();
    }
    if (g_director_ui && g_director_ui->is_live_camera_active_any()) {
      g_director_ui->enter_live_cam_operator_from_panel();
      g_operator_mode.store(true, std::memory_order_release);
    } else {
      g_operator_mode.store(false, std::memory_order_release);
      g_have_op_cursor = false;
    }
  }
  sync_skyrim_input_block();
  SKSE::log::trace("Panel state changed: {} -> {} (source={}).", was_open, open,
                   source);
}

void try_toggle_panel(const char *source) noexcept {
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  auto prev_ms = g_last_toggle_ms.load(std::memory_order_relaxed);
  if (now_ms - prev_ms < 250) {
    SKSE::log::trace("Debounced duplicate toggle from {} ({} ms).", source,
                     now_ms - prev_ms);
    return;
  }
  if (g_last_toggle_ms.compare_exchange_strong(prev_ms, now_ms)) {
    set_panel_open(!g_panel_open.load(), source);
  }
}

void try_toggle_operator_mode() noexcept {
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  auto prev_ms = g_last_op_toggle_ms.load(std::memory_order_relaxed);
  if (now_ms - prev_ms < 250) {
    return;
  }
  if (g_last_op_toggle_ms.compare_exchange_strong(prev_ms, now_ms) &&
      g_director_ui) {
    g_director_ui->toggle_operator_mode();
    const bool now_op = g_director_ui->is_operator_mode_active();
    g_operator_mode.store(now_op, std::memory_order_release);
    if (now_op) {
      set_panel_open(false, "OperatorMode");
      ClipCursor(nullptr);
    } else {
      g_have_op_cursor = false;
    }
    sync_skyrim_input_block();
  }
}

bool is_key_down_vk(int vk) noexcept {
  return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void inject_imgui_inputs_from_win32(const std::array<bool, 256> &cur_vk_down,
                                    bool imgui_active, int wheel_x, int wheel_y,
                                    double dt) noexcept {
  if (!g_imgui_initialized || g_hwnd == nullptr) {
    return;
  }
  ImGuiIO &io = ImGui::GetIO();

  const bool focused = (imgui_active && GetForegroundWindow() == g_hwnd);
  if (focused != g_imgui_focused) {
    g_imgui_focused = focused;
    io.AddFocusEvent(focused);
  }

  if (!focused) {
    for (int b = 0; b < 3; ++b) {
      if (g_prev_mouse_down[static_cast<std::size_t>(b)]) {
        g_prev_mouse_down[static_cast<std::size_t>(b)] = false;
        io.AddMouseButtonEvent(b, false);
      }
    }
    g_key_hold_sec.fill(0.0);
    g_key_repeat_accum.fill(0.0);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    return;
  }

  // Force-inject Win32 cursor & buttons directly so Skyrim DirectInput never
  // starves ImGui tabs/widgets.
  POINT cursor_pt{};
  RECT client_rect{};
  if (GetCursorPos(&cursor_pt) && ScreenToClient(g_hwnd, &cursor_pt) &&
      GetClientRect(g_hwnd, &client_rect)) {
    const float client_w = static_cast<float>(
        std::max<LONG>(1L, client_rect.right - client_rect.left));
    const float client_h = static_cast<float>(
        std::max<LONG>(1L, client_rect.bottom - client_rect.top));
    const float mx =
        static_cast<float>(cursor_pt.x) * (io.DisplaySize.x / client_w);
    const float my =
        static_cast<float>(cursor_pt.y) * (io.DisplaySize.y / client_h);
    io.AddMousePosEvent(mx, my);
  }

  static constexpr std::array<int, 3> kMouseVks = {VK_LBUTTON, VK_RBUTTON,
                                                   VK_MBUTTON};
  for (int b = 0; b < 3; ++b) {
    const bool down = cur_vk_down[static_cast<std::size_t>(
        kMouseVks[static_cast<std::size_t>(b)])];
    if (down != g_prev_mouse_down[static_cast<std::size_t>(b)]) {
      g_prev_mouse_down[static_cast<std::size_t>(b)] = down;
      io.AddMouseButtonEvent(b, down);
      if (b == 0 && down && !g_logged_first_mouse_click.exchange(true)) {
        SKSE::log::trace(
            "Injected first Win32 LMB click into ImGui at ({:.1f}, {:.1f}).",
            io.MousePos.x, io.MousePos.y);
      }
    }
  }

  if (wheel_x != 0 || wheel_y != 0) {
    io.AddMouseWheelEvent(
        static_cast<float>(wheel_x) / static_cast<float>(WHEEL_DELTA),
        static_cast<float>(wheel_y) / static_cast<float>(WHEEL_DELTA));
  }

  bool had_wm_chars = false;
  {
    std::lock_guard<std::mutex> char_lock(g_char_mutex);
    had_wm_chars = !g_pending_chars.empty();
    for (const ImWchar ch : g_pending_chars) {
      io.AddInputCharacterUTF16(static_cast<ImWchar16>(ch));
    }
    g_pending_chars.clear();
  }

  const bool shift = cur_vk_down[VK_SHIFT];
  const bool ctrl = cur_vk_down[VK_CONTROL];
  const bool alt = cur_vk_down[VK_MENU];
  const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
  io.AddKeyEvent(ImGuiMod_Shift, shift);
  io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
  io.AddKeyEvent(ImGuiMod_Alt, alt);

  for (const auto &entry : kNavKeys) {
    const bool down = cur_vk_down[entry.vk];
    if (down != g_prev_vk_down[entry.vk]) {
      io.AddKeyEvent(entry.key, down);
    }
  }
  for (int digit = '0'; digit <= '9'; ++digit) {
    const auto idx = static_cast<std::size_t>(digit);
    if (cur_vk_down[idx] != g_prev_vk_down[idx]) {
      io.AddKeyEvent(static_cast<ImGuiKey>(ImGuiKey_0 + (digit - '0')),
                     cur_vk_down[idx]);
    }
  }
  for (int letter = 'A'; letter <= 'Z'; ++letter) {
    const auto idx = static_cast<std::size_t>(letter);
    if (cur_vk_down[idx] != g_prev_vk_down[idx]) {
      io.AddKeyEvent(static_cast<ImGuiKey>(ImGuiKey_A + (letter - 'A')),
                     cur_vk_down[idx]);
    }
  }

  // Synthesize printable UTF-16 text characters when Skyrim's DirectInput loop
  // skips TranslateMessage() and never dispatches WM_CHAR.
  auto process_printable_vk = [&](std::uint32_t vk) noexcept {
    if (vk >= cur_vk_down.size()) {
      return;
    }
    const bool down = cur_vk_down[vk];
    const bool was_down = g_prev_vk_down[vk];
    if (!down) {
      g_key_hold_sec[vk] = 0.0;
      g_key_repeat_accum[vk] = 0.0;
      return;
    }

    bool should_emit = (!was_down);
    if (was_down) {
      g_key_hold_sec[vk] += dt;
      if (g_key_hold_sec[vk] >= 0.45) {
        g_key_repeat_accum[vk] += dt;
        if (g_key_repeat_accum[vk] >= 0.035) {
          g_key_repeat_accum[vk] = std::fmod(g_key_repeat_accum[vk], 0.035);
          should_emit = true;
        }
      }
    } else {
      g_key_hold_sec[vk] = 0.0;
      g_key_repeat_accum[vk] = 0.0;
    }

    if (should_emit && !had_wm_chars && !ctrl && !alt) {
      const std::u16string text = translate_vk_to_text_utf16(vk, shift, caps_lock);
      for (const char16_t ch : text) {
        io.AddInputCharacterUTF16(static_cast<ImWchar16>(ch));
        if (!g_logged_first_text_char.exchange(true)) {
          SKSE::log::trace(
              "Injected first Win32 text character into ImGui (char=0x{:04X}, WantTextInput={}).",
              static_cast<unsigned int>(ch), io.WantTextInput);
        }
      }
    }
  };

  for (std::uint32_t vk = '0'; vk <= '9'; ++vk) {
    process_printable_vk(vk);
  }
  for (std::uint32_t vk = 'A'; vk <= 'Z'; ++vk) {
    process_printable_vk(vk);
  }
  static constexpr std::array<std::uint8_t, 29> kExtraPrintableVks = {{
      VK_SPACE,     VK_MULTIPLY,   VK_ADD,        VK_SUBTRACT,   VK_DECIMAL,
      VK_DIVIDE,    VK_NUMPAD0,    VK_NUMPAD1,    VK_NUMPAD2,    VK_NUMPAD3,
      VK_NUMPAD4,   VK_NUMPAD5,    VK_NUMPAD6,    VK_NUMPAD7,    VK_NUMPAD8,
      VK_NUMPAD9,   VK_OEM_1,      VK_OEM_PLUS,   VK_OEM_COMMA,  VK_OEM_MINUS,
      VK_OEM_PERIOD,VK_OEM_2,      VK_OEM_3,      VK_OEM_4,      VK_OEM_5,
      VK_OEM_6,     VK_OEM_7,      VK_OEM_8,      VK_OEM_102,
  }};
  for (const std::uint8_t vk : kExtraPrintableVks) {
    process_printable_vk(vk);
  }
}

void poll_inputs_in_present(const std::array<bool, 256> &cur_vk_down,
                            int frame_wheel_y, bool want_capture_mouse,
                            double dt) noexcept {
  if (!g_director_ui || g_hwnd == nullptr || GetForegroundWindow() != g_hwnd) {
    g_prev_vk_down.fill(false);
    g_have_op_cursor = false;
    return;
  }

  auto rising_edge = [&](std::uint32_t vk) noexcept -> bool {
    if (vk >= cur_vk_down.size()) {
      return false;
    }
    return cur_vk_down[vk] && !g_prev_vk_down[vk];
  };

  const bool shift = cur_vk_down[VK_SHIFT];
  const bool ctrl = cur_vk_down[VK_CONTROL];
  const bool alt = cur_vk_down[VK_MENU];
  const bool k_held = cur_vk_down['K'];

  // Unconditional global panic-reset hotkey: works even during rebinding or typing.
  if (ctrl && shift && !alt && rising_edge(VK_F12)) {
    perform_emergency_input_reset_locked("PanicHotkey_CtrlShiftF12", true);
    g_prev_vk_down = cur_vk_down;
    return;
  }

  const bool panel_open = g_panel_open.load();
  const bool op_active = g_director_ui->is_operator_mode_active();
  const bool want_text_input =
      g_imgui_initialized ? ImGui::GetIO().WantTextInput : false;

  if (panel_open && g_director_ui->is_rebinding_hotkey()) {
    if (rising_edge(VK_ESCAPE)) {
      g_director_ui->handle_hotkey_rebind(VK_ESCAPE, shift, ctrl, alt);
      g_prev_vk_down = cur_vk_down;
      return;
    }
    for (std::uint32_t vk = 0x08; vk < 0xFF; ++vk) {
      if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU ||
          vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LCONTROL ||
          vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU) {
        continue;
      }
      if (is_supported_hotkey_vk(vk) && rising_edge(vk)) {
        g_director_ui->handle_hotkey_rebind(vk, shift, ctrl, alt);
        break;
      }
    }
    g_prev_vk_down = cur_vk_down;
    return;
  }

  const bool typing_active = is_skyrim_typing_active();

  const auto &settings = g_director_ui->settings();
  const auto &toggle_hk = settings.toggle_hotkey;
  if (toggle_hk.enabled && is_supported_hotkey_vk(toggle_hk.vk_code) &&
      rising_edge(toggle_hk.vk_code) &&
      matches_hotkey(toggle_hk, toggle_hk.vk_code, shift, ctrl, alt)) {
    if (panel_open || !typing_active) {
      try_toggle_panel("PresentPoll");
    } else {
      SKSE::log::trace("Present poll toggle ignored: typing active.");
    }
  }

  // Global Shift+F11 hotkey to enter/exit Camera Operator Mode (avoids F9 Quickload)
  if (shift && !ctrl && !alt && rising_edge(VK_F11) &&
      !(panel_open && want_text_input) && !typing_active) {
    try_toggle_operator_mode();
  }

  if (panel_open && !want_text_input && rising_edge(VK_ESCAPE)) {
    set_panel_open(false, "PresentPollEsc");
  } else if (!panel_open && op_active && rising_edge(VK_ESCAPE)) {
    set_panel_open(true, "BlockingEscPanel");
  }

  // Global Shift+Key recording transport hotkeys (work during gameplay OR in
  // panel when not typing).
  if (!typing_active && !(panel_open && want_text_input)) {
    if (settings.rec_start_hotkey.enabled &&
        rising_edge(settings.rec_start_hotkey.vk_code) &&
        matches_hotkey(settings.rec_start_hotkey,
                       settings.rec_start_hotkey.vk_code, shift, ctrl, alt)) {
      (void)g_director_ui->start_recording({});
    } else if (settings.rec_stop_hotkey.enabled &&
               rising_edge(settings.rec_stop_hotkey.vk_code) &&
               matches_hotkey(settings.rec_stop_hotkey,
                              settings.rec_stop_hotkey.vk_code, shift, ctrl,
                              alt)) {
      (void)g_director_ui->stop_recording(false);
    } else if (settings.rec_pause_hotkey.enabled &&
               rising_edge(settings.rec_pause_hotkey.vk_code) &&
               matches_hotkey(settings.rec_pause_hotkey,
                              settings.rec_pause_hotkey.vk_code, shift, ctrl,
                              alt)) {
      (void)g_director_ui->toggle_recording_pause();
    }
  }

  // In-panel Scope B NLE shortcuts when user is not typing and NOT in Record Live Camera mode.
  const bool in_record_tab = g_director_ui->is_record_tab_active();
  const bool live_cam_blocking =
      !typing_active && !want_text_input &&
      (op_active || g_director_ui->is_live_camera_blocking_enabled());

  if (panel_open && !want_text_input && !in_record_tab) {
    static constexpr std::array<std::uint32_t, 21> kNleVks = {
        'J',    'K',      'L',      VK_SPACE, VK_LEFT,   VK_RIGHT, VK_HOME,
        VK_END, VK_OEM_4, VK_OEM_6, 'I',      'O',       'A',      'C',
        '1',    '2',      '3',      '4',      VK_DELETE, 'Z',      'Y'};
    for (const auto vk : kNleVks) {
      if (rising_edge(vk)) {
        g_director_ui->handle_nle_keydown(vk, ctrl, k_held, false);
      }
    }
    if (ctrl) {
      for (const std::uint32_t ctrl_vk :
           {static_cast<std::uint32_t>('D'), static_cast<std::uint32_t>('S'),
            static_cast<std::uint32_t>(VK_OEM_PLUS),
            static_cast<std::uint32_t>(VK_ADD),
            static_cast<std::uint32_t>(VK_OEM_MINUS),
            static_cast<std::uint32_t>(VK_SUBTRACT)}) {
        if (rising_edge(ctrl_vk)) {
          g_director_ui->handle_nle_keydown(ctrl_vk, true, k_held, false);
        }
      }
    }
  } else if (live_cam_blocking) {
    for (int r = 0; r < 4; ++r) {
      if (rising_edge(static_cast<std::uint32_t>('1' + r))) {
        g_director_ui->select_operator_camera(r);
      }
    }

    CameraOperatorInput op_in{};
    op_in.move_forward =
        (cur_vk_down['W'] ? 1.0F : 0.0F) - (cur_vk_down['S'] ? 1.0F : 0.0F);
    op_in.move_right =
        (cur_vk_down['D'] ? 1.0F : 0.0F) - (cur_vk_down['A'] ? 1.0F : 0.0F);
    op_in.move_up =
        ((cur_vk_down[VK_SPACE] || cur_vk_down['E']) ? 1.0F : 0.0F) -
        ((cur_vk_down['C'] || cur_vk_down['Q']) ? 1.0F : 0.0F);
    const bool lens_chord = shift && ctrl && !alt;
    op_in.shift_held = shift;
    op_in.ctrl_held = ctrl;
    op_in.alt_held = alt;
    op_in.focus_chord_held = lens_chord && cur_vk_down['F'];
    op_in.stops_chord_held = lens_chord && cur_vk_down['V'];
    op_in.zoom_chord_held = lens_chord && cur_vk_down['Z'];
    op_in.select_focus_mode_pressed = lens_chord && rising_edge('F');
    op_in.select_stops_mode_pressed = lens_chord && rising_edge('V');
    op_in.select_zoom_mode_pressed = lens_chord && rising_edge('Z');
    op_in.toggle_view_pressed = !shift && !ctrl && !alt && rising_edge('F');
    op_in.toggle_lock_pressed = !shift && !ctrl && !alt && rising_edge('L');
    op_in.focus_near_pressed = rising_edge(VK_OEM_4);
    op_in.focus_far_pressed = rising_edge(VK_OEM_6);
    op_in.stop_down_pressed = rising_edge(VK_OEM_MINUS) || rising_edge(VK_SUBTRACT);
    op_in.stop_up_pressed = rising_edge(VK_OEM_PLUS) || rising_edge(VK_ADD);
    op_in.reset_rig_pressed = !shift && !ctrl && !alt && rising_edge('R');

    if (!want_capture_mouse && frame_wheel_y != 0) {
      op_in.wheel_steps =
          static_cast<float>(frame_wheel_y) / static_cast<float>(WHEEL_DELTA);
    }

    // RMB drag aim/orbit OR arrow keys fallback
    if (cur_vk_down[VK_RBUTTON] && !want_capture_mouse) {
      POINT cur_pt{};
      if (GetCursorPos(&cur_pt)) {
        if (!g_have_op_cursor) {
          g_prev_op_cursor = cur_pt;
          g_have_op_cursor = true;
        } else {
          op_in.look_dx_px = static_cast<float>(cur_pt.x - g_prev_op_cursor.x);
          op_in.look_dy_px = static_cast<float>(cur_pt.y - g_prev_op_cursor.y);
          SetCursorPos(g_prev_op_cursor.x, g_prev_op_cursor.y);
        }
      }
    } else {
      g_have_op_cursor = false;
    }
    const float key_look = 450.0F * static_cast<float>(dt);
    op_in.look_dx_px += ((cur_vk_down[VK_RIGHT] ? 1.0F : 0.0F) -
                         (cur_vk_down[VK_LEFT] ? 1.0F : 0.0F)) *
                        key_look;
    op_in.look_dy_px += ((cur_vk_down[VK_DOWN] ? 1.0F : 0.0F) -
                         (cur_vk_down[VK_UP] ? 1.0F : 0.0F)) *
                        key_look;

    g_director_ui->step_operator_controls(op_in, dt);
  } else {
    g_have_op_cursor = false;
  }

  g_prev_vk_down = cur_vk_down;
}

LRESULT call_original_wndproc(HWND hwnd, UINT msg, WPARAM wparam,
                              LPARAM lparam) {
  WNDPROC orig = g_orig_wndproc.load(std::memory_order_acquire);
  if (orig == nullptr) {
    return g_hwnd_is_unicode ? DefWindowProcW(hwnd, msg, wparam, lparam)
                             : DefWindowProcA(hwnd, msg, wparam, lparam);
  }
  return g_hwnd_is_unicode ? CallWindowProcW(orig, hwnd, msg, wparam, lparam)
                           : CallWindowProcA(orig, hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK hooked_wndproc(HWND hwnd, UINT msg, WPARAM wparam,
                                LPARAM lparam) {
  try {
    if (!g_logged_first_wndproc.exchange(true)) {
      SKSE::log::trace("First WndProc message observed: hwnd={:p}, msg=0x{:X}.",
                       static_cast<const void *>(hwnd), msg);
    }

    if (msg == WM_CLOSE || msg == WM_DESTROY) {
      WNDPROC saved_orig = g_orig_wndproc.load(std::memory_order_acquire);
      const bool unicode = g_hwnd_is_unicode;
      shutdown_overlay_resources(msg == WM_DESTROY);
      if (saved_orig == nullptr) {
        return unicode ? DefWindowProcW(hwnd, msg, wparam, lparam)
                       : DefWindowProcA(hwnd, msg, wparam, lparam);
      }
      return unicode ? CallWindowProcW(saved_orig, hwnd, msg, wparam, lparam)
                     : CallWindowProcA(saved_orig, hwnd, msg, wparam, lparam);
    }

    if (msg == WM_KILLFOCUS ||
        (msg == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)) {
      // Pause operator/panel inputs cleanly while unfocused without dropping
      // the user's framing session or closing the studio panel.
      g_have_op_cursor = false;
      g_prev_vk_down.fill(false);
      return call_original_wndproc(hwnd, msg, wparam, lparam);
    }

    const bool panel_open = g_panel_open.load(std::memory_order_acquire);
    const bool op_blocking =
        g_operator_mode.load(std::memory_order_acquire) &&
        !is_skyrim_typing_active();
    if (panel_open || op_blocking) {
      if (msg == WM_MOUSEWHEEL) {
        g_pending_wheel_y.fetch_add(GET_WHEEL_DELTA_WPARAM(wparam),
                                    std::memory_order_relaxed);
        return 0;
      }
      if (msg == WM_MOUSEHWHEEL) {
        g_pending_wheel_x.fetch_add(-GET_WHEEL_DELTA_WPARAM(wparam),
                                    std::memory_order_relaxed);
        return 0;
      }
      if (msg == WM_CHAR && g_panel_open.load()) {
        std::lock_guard<std::mutex> char_lock(g_char_mutex);
        if (g_pending_chars.size() < 64) {
          if (g_hwnd_is_unicode) {
            if (wparam > 0 && wparam < 0x10000) {
              g_pending_chars.push_back(static_cast<ImWchar>(wparam));
            }
          } else {
            const char ch = static_cast<char>(wparam & 0xFF);
            wchar_t wch = 0;
            if (MultiByteToWideChar(CP_ACP, MB_PRECOMPOSED, &ch, 1, &wch, 1) > 0 &&
                wch > 0) {
              g_pending_chars.push_back(static_cast<ImWchar>(wch));
            }
          }
        }
        return 0;
      }
      if (msg == WM_SETCURSOR) {
        SetCursor(nullptr);
        return TRUE;
      }
      if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
          (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_INPUT) {
        return 0;
      }
    }
  } catch (const std::exception &error) {
    SKSE::log::error("Exception in hooked_wndproc: {}", error.what());
  } catch (...) {
    SKSE::log::error("Unknown exception in hooked_wndproc.");
  }
  return call_original_wndproc(hwnd, msg, wparam, lparam);
}

void ensure_imgui_initialized(IDXGISwapChain *swap_chain) {
  if (g_imgui_initialized || swap_chain == nullptr) {
    return;
  }
  const HRESULT dev_hr = swap_chain->GetDevice(
      __uuidof(ID3D11Device), reinterpret_cast<void **>(&g_device));
  if (FAILED(dev_hr) || g_device == nullptr) {
    SKSE::log::error("IDXGISwapChain::GetDevice failed: hr=0x{:08X}.",
                     static_cast<std::uint32_t>(dev_hr));
    return;
  }
  g_device->GetImmediateContext(&g_context);
  if (g_context == nullptr) {
    SKSE::log::error("ID3D11Device::GetImmediateContext returned null.");
    g_device->Release();
    g_device = nullptr;
    return;
  }

  RECT client_rect{};
  GetClientRect(g_hwnd, &client_rect);
  SKSE::log::trace(
      "Initializing ImGui: device={:p}, context={:p}, hwnd={:p}, "
      "clientRect={}x{}.",
      static_cast<const void *>(g_device), static_cast<const void *>(g_context),
      static_cast<const void *>(g_hwnd), client_rect.right - client_rect.left,
      client_rect.bottom - client_rect.top);

  IMGUI_CHECKVERSION();
  ImGuiContext *prev_ctx = ImGui::GetCurrentContext();
  g_imgui_ctx = ImGui::CreateContext();
  ImGui::SetCurrentContext(g_imgui_ctx);
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  apply_charcoal_style();

  const bool win32_ok = ImGui_ImplWin32_Init(g_hwnd);
  const bool dx11_ok = ImGui_ImplDX11_Init(g_device, g_context);
  g_last_frame = std::chrono::steady_clock::now();
  g_imgui_start = g_last_frame;
  g_imgui_initialized = win32_ok && dx11_ok;
  if (prev_ctx != nullptr) {
    ImGui::SetCurrentContext(prev_ctx);
  }
  SKSE::log::trace("ImGui backends initialized: win32={}, dx11={}.", win32_ok,
                   dx11_ok);
}

void render_overlay_frame(IDXGISwapChain *swap_chain,
                          const char *entry_point) noexcept {
  if (g_shutdown_done.load()) {
    return;
  }
  thread_local bool in_render = false;
  if (in_render) {
    return;
  }
  in_render = true;
  try {
    if (!g_logged_first_present.exchange(true)) {
      SKSE::log::trace("First DX11 present observed via {} (swap_chain={:p}).",
                       entry_point, static_cast<const void *>(swap_chain));
    }

    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (!g_director_ui || !g_scene_bridge) {
      in_render = false;
      return;
    }
    ensure_imgui_initialized(swap_chain);
    ensure_render_target(swap_chain);

    bool req_open = false;
    if (g_director_ui->consume_requested_panel_open(req_open)) {
      set_panel_open(req_open, "DirectorUI");
    }

    std::array<bool, 256> cur_vk_down{};
    if (g_hwnd != nullptr && GetForegroundWindow() == g_hwnd) {
      for (std::size_t vk = 1; vk < cur_vk_down.size(); ++vk) {
        cur_vk_down[vk] = is_key_down_vk(static_cast<int>(vk));
      }
    }

    const auto now = std::chrono::steady_clock::now();
    const double raw_dt =
        std::chrono::duration<double>(now - g_last_frame).count();
    const double dt = std::clamp(raw_dt, 0.0, 0.25);
    const double since_start =
        std::chrono::duration<double>(now - g_imgui_start).count();
    g_last_frame = now;

    int frame_wheel_y = 0;
    int frame_wheel_x = 0;
    bool want_capture_mouse = false;

    if (g_imgui_initialized && g_main_rtv != nullptr) {
      if (g_game_loaded_notified.exchange(false, std::memory_order_acq_rel)) {
        g_director_ui->on_game_loaded();
      }
      g_director_ui->record_present_frame_ms(raw_dt * 1000.0);
      g_vram_poll_accum += dt;
      if (g_vram_poll_accum >= 1.0) {
        g_vram_poll_accum = 0.0;
        std::uint64_t vram_used = 0ULL;
        std::uint64_t vram_budget = 0ULL;
        IDXGIDevice *dxgi_dev = nullptr;
        if (g_device != nullptr &&
            SUCCEEDED(g_device->QueryInterface(
                __uuidof(IDXGIDevice),
                reinterpret_cast<void **>(&dxgi_dev))) &&
            dxgi_dev != nullptr) {
          IDXGIAdapter *adapter = nullptr;
          if (SUCCEEDED(dxgi_dev->GetAdapter(&adapter)) &&
              adapter != nullptr) {
            IDXGIAdapter3 *adapter3 = nullptr;
            if (SUCCEEDED(adapter->QueryInterface(
                    __uuidof(IDXGIAdapter3),
                    reinterpret_cast<void **>(&adapter3))) &&
                adapter3 != nullptr) {
              DXGI_QUERY_VIDEO_MEMORY_INFO vinfo{};
              if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(
                      0U, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vinfo))) {
                vram_used = vinfo.CurrentUsage;
                vram_budget = vinfo.Budget;
              }
              adapter3->Release();
            }
            adapter->Release();
          }
          dxgi_dev->Release();
        }
        PROCESS_MEMORY_COUNTERS pmc{};
        pmc.cb = sizeof(pmc);
        (void)K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
        g_director_ui->update_resource_telemetry(
            vram_used, vram_budget,
            static_cast<std::uint64_t>(pmc.WorkingSetSize),
            g_scene_bridge->last_task_duration_us());
      }

      // Capture clean Skyrim backbuffer BEFORE drawing ImGui HUD / 3D Props / Panel!
      g_director_ui->capture_backbuffer_if_recording(
          g_device, g_context, swap_chain, g_backbuffer_width, g_backbuffer_height);
      g_director_ui->tick_recording(dt);
      g_director_ui->tick_scene_bridge(*g_scene_bridge);

      const bool panel_open = g_panel_open.load();
      const bool op_active = g_director_ui->is_operator_mode_active();
      g_operator_mode.store(op_active, std::memory_order_release);
      sync_skyrim_input_block();

      const bool show_startup_toast =
          (!panel_open && !op_active && since_start >= 0.0 && since_start <= 8.0);
      const bool hud_needs_frame =
          g_director_ui->storage_status().health != StorageHealth::ok;

      const bool preview_needed =
          panel_open || op_active || g_director_ui->is_popout_monitor_open() ||
          g_director_ui->is_live_camera_active_any();
      if (preview_needed) {
        if (g_director_ui->governor_policy().allow_new_gpu_alloc ||
            panel_open) {
          g_director_ui->upload_preview_texture(g_device, g_context);
        }
        g_preview_was_active = true;
      } else if (g_preview_was_active) {
        g_director_ui->release_idle_preview_gpu();
        g_preview_was_active = false;
      }

      frame_wheel_y = g_pending_wheel_y.exchange(0, std::memory_order_relaxed);
      frame_wheel_x = g_pending_wheel_x.exchange(0, std::memory_order_relaxed);

      ImGuiContext *prev_ctx = ImGui::GetCurrentContext();
      if (g_imgui_ctx != nullptr) {
        ImGui::SetCurrentContext(g_imgui_ctx);
      }

      ImGui_ImplDX11_NewFrame();
      ImGui_ImplWin32_NewFrame();
      ImGuiIO &io = ImGui::GetIO();
      if (io.DisplaySize.x <= 0.0F || io.DisplaySize.y <= 0.0F) {
        io.DisplaySize = ImVec2(
            static_cast<float>(std::max<UINT>(g_backbuffer_width, 1280U)),
            static_cast<float>(std::max<UINT>(g_backbuffer_height, 720U)));
      }
      inject_imgui_inputs_from_win32(cur_vk_down, panel_open || op_active,
                                     frame_wheel_x, frame_wheel_y, dt);
      if (panel_open && g_director_ui->is_live_camera_blocking_enabled() &&
          !io.WantTextInput) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
      } else {
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
      }
      io.MouseDrawCursor =
          panel_open || (op_active && !cur_vk_down[VK_RBUTTON]);
      ImGui::NewFrame();

      g_director_ui->render_live_cam_edge_glow();
      g_director_ui->render_3d_camera_props_overlay();
      g_director_ui->render_hud_strip();
      if (op_active) {
        g_director_ui->render_operator_preview_monitor();
      }

      if (panel_open) {
        bool open = true;
        g_director_ui->render(open, dt);
        g_director_ui->render_popout_monitor();
        if (!open) {
          set_panel_open(false, "ImGuiCloseButton");
        }
      } else {
        g_director_ui->render_popout_monitor();
      }
      if (!panel_open && show_startup_toast && !hud_needs_frame) {
        ImGui::SetNextWindowPos(ImVec2(16.0F, 64.0F), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.75F);
        constexpr ImGuiWindowFlags kToastFlags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##SkyrimCinemaReadyToast", nullptr, kToastFlags)) {
          ImGui::Text(
              "Skyrim Cinema Ready  |  Panel: %s  |  Blocking: Shift+F11  |  "
              "Rec: %s  |  Reset: Ctrl+Shift+F12",
              format_hotkey(g_director_ui->settings().toggle_hotkey).c_str(),
              format_hotkey(g_director_ui->settings().rec_start_hotkey).c_str());
        }
        ImGui::End();
      }

      want_capture_mouse = io.WantCaptureMouse;
      ImGui::Render();
      ImDrawData *draw_data = ImGui::GetDrawData();
      if (panel_open && !g_logged_first_panel_render.exchange(true)) {
        SKSE::log::trace("Rendering Director Panel frame: DisplaySize={}x{}, "
                         "CmdLists={}, TotalVtx={}.",
                         io.DisplaySize.x, io.DisplaySize.y,
                         draw_data != nullptr ? draw_data->CmdListsCount : 0,
                         draw_data != nullptr ? draw_data->TotalVtxCount : 0);
      }

      if (draw_data != nullptr && draw_data->CmdListsCount > 0) {
        ID3D11RenderTargetView *prev_rtv = nullptr;
        ID3D11DepthStencilView *prev_dsv = nullptr;
        ID3D11BlendState *prev_blend = nullptr;
        FLOAT prev_blend_factor[4]{0.0F, 0.0F, 0.0F, 0.0F};
        UINT prev_sample_mask = 0xFFFFFFFFU;
        ID3D11DepthStencilState *prev_dss = nullptr;
        UINT prev_stencil_ref = 0U;
        ID3D11RasterizerState *prev_rs = nullptr;

        g_context->OMGetRenderTargets(1, &prev_rtv, &prev_dsv);
        g_context->OMGetBlendState(&prev_blend, prev_blend_factor,
                                   &prev_sample_mask);
        g_context->OMGetDepthStencilState(&prev_dss, &prev_stencil_ref);
        g_context->RSGetState(&prev_rs);

        g_context->OMSetRenderTargets(1, &g_main_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(draw_data);

        g_context->OMSetRenderTargets(1, &prev_rtv, prev_dsv);
        g_context->OMSetBlendState(prev_blend, prev_blend_factor,
                                   prev_sample_mask);
        g_context->OMSetDepthStencilState(prev_dss, prev_stencil_ref);
        g_context->RSSetState(prev_rs);

        if (prev_rs != nullptr) {
          prev_rs->Release();
        }
        if (prev_dss != nullptr) {
          prev_dss->Release();
        }
        if (prev_blend != nullptr) {
          prev_blend->Release();
        }
        if (prev_rtv != nullptr) {
          prev_rtv->Release();
        }
        if (prev_dsv != nullptr) {
          prev_dsv->Release();
        }
      }

      if (prev_ctx != nullptr && prev_ctx != g_imgui_ctx) {
        ImGui::SetCurrentContext(prev_ctx);
      }
    }

    {
      ImGuiContext *prev_poll_ctx = ImGui::GetCurrentContext();
      if (g_imgui_ctx != nullptr) {
        ImGui::SetCurrentContext(g_imgui_ctx);
      }
      poll_inputs_in_present(cur_vk_down, frame_wheel_y, want_capture_mouse, dt);
      if (prev_poll_ctx != nullptr && prev_poll_ctx != g_imgui_ctx) {
        ImGui::SetCurrentContext(prev_poll_ctx);
      }
    }
  } catch (const std::exception &error) {
    SKSE::log::error("Exception in render_overlay_frame ({}): {}", entry_point,
                     error.what());
  } catch (...) {
    SKSE::log::error("Unknown exception in render_overlay_frame ({}).",
                     entry_point);
  }
  in_render = false;
}

HRESULT STDMETHODCALLTYPE hooked_present(IDXGISwapChain *swap_chain,
                                         UINT sync_interval, UINT flags) {
  render_overlay_frame(swap_chain, "Present");
  PresentFn orig = g_orig_present.load(std::memory_order_acquire);
  return orig != nullptr ? orig(swap_chain, sync_interval, flags) : S_OK;
}

HRESULT STDMETHODCALLTYPE
hooked_present1(IDXGISwapChain1 *swap_chain, UINT sync_interval, UINT flags,
                const DXGI_PRESENT_PARAMETERS *present_params) {
  render_overlay_frame(swap_chain, "Present1");
  Present1Fn orig = g_orig_present1.load(std::memory_order_acquire);
  return orig != nullptr ? orig(swap_chain, sync_interval, flags, present_params)
                         : S_OK;
}

HRESULT STDMETHODCALLTYPE hooked_resize_buffers(IDXGISwapChain *swap_chain,
                                                UINT buffer_count, UINT width,
                                                UINT height,
                                                DXGI_FORMAT new_format,
                                                UINT swap_chain_flags) {
  ResizeBuffersFn orig =
      g_orig_resize_buffers.load(std::memory_order_acquire);
  if (g_shutdown_done.load()) {
    return orig != nullptr ? orig(swap_chain, buffer_count, width, height,
                                  new_format, swap_chain_flags)
                           : S_OK;
  }
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    SKSE::log::trace("ResizeBuffers called: {}x{}.", width, height);
    if (g_director_ui) {
      g_director_ui->on_resize_buffers();
    }
    release_render_target();
  } catch (const std::exception &error) {
    SKSE::log::error("Exception in hooked_resize_buffers: {}", error.what());
  } catch (...) {
  }
  return orig != nullptr ? orig(swap_chain, buffer_count, width, height,
                                new_format, swap_chain_flags)
                         : S_OK;
}

template <typename FnPtr>
bool patch_vtable_slot(void **vtable, std::size_t slot, void *replacement,
                       std::atomic<FnPtr> &original_slot) noexcept {
  DWORD old_protect = 0;
  if (!VirtualProtect(&vtable[slot], sizeof(void *), PAGE_READWRITE,
                      &old_protect)) {
    return false;
  }
  original_slot.store(reinterpret_cast<FnPtr>(vtable[slot]),
                      std::memory_order_release);
  vtable[slot] = replacement;
  DWORD dummy = 0;
  VirtualProtect(&vtable[slot], sizeof(void *), old_protect, &dummy);
  return true;
}

template <typename FnPtr>
void unpatch_vtable_slot(void **vtable, std::size_t slot,
                         std::atomic<FnPtr> &original_slot) noexcept {
  if (vtable == nullptr) {
    return;
  }
  FnPtr orig = original_slot.exchange(nullptr, std::memory_order_acq_rel);
  if (orig == nullptr) {
    return;
  }
  DWORD old_protect = 0;
  if (VirtualProtect(&vtable[slot], sizeof(void *), PAGE_READWRITE,
                      &old_protect)) {
    vtable[slot] = reinterpret_cast<void *>(orig);
    DWORD dummy = 0;
    VirtualProtect(&vtable[slot], sizeof(void *), old_protect, &dummy);
  }
}
} // namespace

void notify_game_loaded_for_overlay() noexcept {
  g_game_loaded_notified.store(true, std::memory_order_release);
}

SccResult dispatch_scc_from_console(std::string_view command_line) {
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (!g_director_ui) {
      SccResult res;
      res.recognized = true;
      res.ok = false;
      res.lines.push_back("[scc] Director UI is not initialized yet.");
      return res;
    }
    return execute_scc_command(command_line, *g_director_ui);
  } catch (const std::exception &error) {
    SccResult res;
    res.recognized = true;
    res.ok = false;
    res.lines.push_back(std::string{"[scc] Internal error: "} + error.what());
    return res;
  }
}

bool install_dx11_overlay(const std::filesystem::path &ini_path,
                          const std::filesystem::path &profiles_dir,
                          const std::filesystem::path &default_export_dir,
                          const std::filesystem::path &default_takes_dir) {
  if (g_installed.load()) {
    return true;
  }
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (!g_scene_bridge) {
      g_scene_bridge = std::make_unique<SkyrimSceneBridge>();
    }
    if (!g_director_ui) {
      g_director_ui = std::make_unique<DirectorUI>();
    }
    std::optional<DevScenario> pending_dev_scenario;
    {
      std::array<wchar_t, 1024> env_buf{};
      const DWORD env_len = GetEnvironmentVariableW(
          L"SKYRIM_CINEMA_DEV_SCENARIO", env_buf.data(),
          static_cast<DWORD>(env_buf.size()));
      if (env_len > 0 && env_len < env_buf.size()) {
        try {
          const std::filesystem::path sc_path{env_buf.data()};
          DevScenario sc = load_dev_scenario(sc_path);
          if (!sc.profile_file.empty()) {
            std::filesystem::path p_src{sc.profile_file};
            if (p_src.is_relative()) {
              p_src = sc_path.parent_path() / p_src;
            }
            CameraProfile custom_prof = load_profile(p_src);
            if (!custom_prof.builtin) {
              std::error_code ec;
              std::filesystem::create_directories(profiles_dir, ec);
              save_profile(custom_prof, profiles_dir / (custom_prof.id + ".json"),
                           SaveMode::replace_existing);
              if (sc.profile_id.empty()) {
                sc.profile_id = custom_prof.id;
              }
            }
          }
          pending_dev_scenario = std::move(sc);
        } catch (const std::exception &sc_err) {
          SKSE::log::warn("[DEV SCENARIO] Failed to load '{}': {}",
                          std::filesystem::path{env_buf.data()}.string(),
                          sc_err.what());
        }
      }
    }

    g_director_ui->initialize(ini_path, profiles_dir, default_export_dir,
                              default_takes_dir);
    if (pending_dev_scenario.has_value()) {
      g_director_ui->arm_dev_scenario(*pending_dev_scenario);
      g_scene_bridge->set_dev_autoload_save(pending_dev_scenario->autoload_save);
      SKSE::log::info("[DEV SCENARIO] Armed '{}' (autoload='{}', profile='{}').",
                      pending_dev_scenario->name,
                      pending_dev_scenario->autoload_save,
                      pending_dev_scenario->profile_id);
    }
    {
      std::array<wchar_t, 1024> csv_buf{};
      const DWORD csv_len = GetEnvironmentVariableW(
          L"SKYRIM_CINEMA_STRESS_TELEMETRY", csv_buf.data(),
          static_cast<DWORD>(csv_buf.size()));
      if (csv_len > 0 && csv_len < csv_buf.size()) {
        std::array<wchar_t, 128> tier_buf{};
        const DWORD t_len = GetEnvironmentVariableW(
            L"SKYRIM_CINEMA_STRESS_TIER", tier_buf.data(),
            static_cast<DWORD>(tier_buf.size()));
        const std::string tier =
            (t_len > 0 && t_len < tier_buf.size())
                ? std::filesystem::path{tier_buf.data()}.string()
                : std::string{"tier0"};
        const std::filesystem::path csv_path{csv_buf.data()};
        g_director_ui->configure_stress_telemetry(csv_path, tier);
        SKSE::log::info(
            "[StressTelemetry] 1 Hz CSV telemetry armed -> '{}' (tier='{}').",
            csv_path.string(), tier);
      }
    }
    g_director_ui->set_controlmap_rescan_callback(
        &request_async_skyrim_control_map);
    g_director_ui->set_force_reset_controls_callback(
        [](const char *src, bool close_panel) {
          perform_emergency_input_reset_locked(src, close_panel);
        });
    g_director_ui->set_request_input_diag_callback([]() {
      if (g_scene_bridge) {
        g_scene_bridge->request_diagnostics_refresh_async();
      }
    });
    auto live_bindings =
        SkyrimSceneBridge::collect_live_control_map_on_game_thread();
    SKSE::log::info(
        "Scanned {} Skyrim ControlMap keyboard bindings for conflict checks.",
        live_bindings.size());
    g_director_ui->set_game_key_bindings(std::move(live_bindings));

    if (auto logger = spdlog::default_logger()) {
      const auto level = g_director_ui->settings().trace_logging
                             ? spdlog::level::trace
                             : spdlog::level::info;
      logger->set_level(level);
      logger->flush_on(spdlog::level::warn);
    }

    auto *renderer_data = RE::BSGraphics::Renderer::GetRendererData();
    auto *cur_win = RE::BSGraphics::Renderer::GetCurrentRenderWindow();
    SKSE::log::trace("Renderer pointers: rendererData={:p}, forwarder={:p}, "
                     "context={:p}, curWin={:p}.",
                     static_cast<const void *>(renderer_data),
                     renderer_data != nullptr
                         ? static_cast<const void *>(renderer_data->forwarder)
                         : nullptr,
                     renderer_data != nullptr
                         ? static_cast<const void *>(renderer_data->context)
                         : nullptr,
                     static_cast<const void *>(cur_win));

    if (renderer_data == nullptr || renderer_data->forwarder == nullptr ||
        renderer_data->context == nullptr) {
      SKSE::log::error(
          "DX11 RendererData is not ready; Director overlay unavailable.");
      return false;
    }

    const auto *win = (cur_win != nullptr && cur_win->swapChain != nullptr)
                          ? cur_win
                          : &renderer_data->renderWindows[0];
    auto *swap_chain = reinterpret_cast<IDXGISwapChain *>(win->swapChain);
    auto *hwnd = reinterpret_cast<HWND>(win->hWnd);
    SKSE::log::trace(
        "Selected RenderWindow: swapChain={:p}, win.hWnd={:p}, winSize={}x{}.",
        static_cast<const void *>(swap_chain), static_cast<const void *>(hwnd),
        win->windowWidth, win->windowHeight);

    if (swap_chain == nullptr) {
      SKSE::log::error("DX11 SwapChain is null; Director overlay unavailable.");
      return false;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    const HRESULT desc_hr = swap_chain->GetDesc(&desc);
    SKSE::log::trace("SwapChain::GetDesc: hr=0x{:08X}, OutputWindow={:p}, "
                     "Buffer={}x{}, Format={}, Windowed={}, SwapEffect={}.",
                     static_cast<std::uint32_t>(desc_hr),
                     static_cast<const void *>(desc.OutputWindow),
                     desc.BufferDesc.Width, desc.BufferDesc.Height,
                     static_cast<unsigned int>(desc.BufferDesc.Format),
                     desc.Windowed != FALSE,
                     static_cast<unsigned int>(desc.SwapEffect));

    if (SUCCEEDED(desc_hr) && desc.OutputWindow != nullptr) {
      hwnd = desc.OutputWindow;
    }
    if (hwnd == nullptr) {
      SKSE::log::error("Skyrim HWND is null; Director overlay unavailable.");
      return false;
    }
    g_hwnd = hwnd;
    g_hwnd_is_unicode = (IsWindowUnicode(g_hwnd) != FALSE);
    g_backbuffer_width = desc.BufferDesc.Width;
    g_backbuffer_height = desc.BufferDesc.Height;

    void **vtable = *reinterpret_cast<void ***>(swap_chain);
    g_swapchain_vtable = vtable;
    if (!patch_vtable_slot(vtable, 8, reinterpret_cast<void *>(&hooked_present),
                           g_orig_present)) {
      SKSE::log::error(
          "Failed to patch IDXGISwapChain::Present vtable for Director overlay.");
      return false;
    }
    if (!patch_vtable_slot(vtable, 13,
                           reinterpret_cast<void *>(&hooked_resize_buffers),
                           g_orig_resize_buffers)) {
      unpatch_vtable_slot(vtable, 8, g_orig_present);
      SKSE::log::error(
          "Failed to patch IDXGISwapChain::ResizeBuffers vtable for Director overlay.");
      return false;
    }
    SKSE::log::trace(
        "Patched IDXGISwapChain vtable {:p}: Present={}, ResizeBuffers={}.",
        static_cast<const void *>(vtable),
        reinterpret_cast<const void *>(g_orig_present.load()),
        reinterpret_cast<const void *>(g_orig_resize_buffers.load()));

    IDXGISwapChain1 *swap_chain1 = nullptr;
    if (SUCCEEDED(swap_chain->QueryInterface(
            __uuidof(IDXGISwapChain1),
            reinterpret_cast<void **>(&swap_chain1))) &&
        swap_chain1 != nullptr) {
      void **vtable1 = *reinterpret_cast<void ***>(swap_chain1);
      if (patch_vtable_slot(vtable1, 22,
                            reinterpret_cast<void *>(&hooked_present1),
                            g_orig_present1)) {
        g_swapchain1_vtable = vtable1;
        SKSE::log::trace("Patched IDXGISwapChain1::Present1={}.",
                         reinterpret_cast<const void *>(g_orig_present1.load()));
      }
      swap_chain1->Release();
    }

    // Store existing WndProc before subclassing so concurrent messages never see null.
    const LONG_PTR existing_proc =
        g_hwnd_is_unicode ? GetWindowLongPtrW(g_hwnd, GWLP_WNDPROC)
                          : GetWindowLongPtrA(g_hwnd, GWLP_WNDPROC);
    g_orig_wndproc.store(reinterpret_cast<WNDPROC>(existing_proc),
                         std::memory_order_release);

    SetLastError(0);
    const LONG_PTR prev =
        g_hwnd_is_unicode
            ? SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC,
                                reinterpret_cast<LONG_PTR>(&hooked_wndproc))
            : SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC,
                                reinterpret_cast<LONG_PTR>(&hooked_wndproc));
    if (prev == 0 && GetLastError() != 0) {
      unpatch_vtable_slot(g_swapchain1_vtable, 22, g_orig_present1);
      unpatch_vtable_slot(vtable, 13, g_orig_resize_buffers);
      unpatch_vtable_slot(vtable, 8, g_orig_present);
      g_orig_wndproc.store(nullptr, std::memory_order_release);
      SKSE::log::error(
          "Failed to subclass Skyrim HWND for input (Win32 error {}).",
          GetLastError());
      return false;
    }
    if (prev != 0) {
      g_orig_wndproc.store(reinterpret_cast<WNDPROC>(prev),
                           std::memory_order_release);
    }
    SKSE::log::trace("Subclassed HWND {:p} (unicode={}, orig WndProc={:p}).",
                     static_cast<const void *>(g_hwnd), g_hwnd_is_unicode,
                     reinterpret_cast<const void *>(g_orig_wndproc.load()));

    g_installed.store(true);
    SKSE::log::info("Director overlay installed. Toggle: {}, RecStart: {}, "
                    "RecPause: {}, RecStop: {}, TraceLogging: {}.",
                    format_hotkey(g_director_ui->settings().toggle_hotkey),
                    format_hotkey(g_director_ui->settings().rec_start_hotkey),
                    format_hotkey(g_director_ui->settings().rec_pause_hotkey),
                    format_hotkey(g_director_ui->settings().rec_stop_hotkey),
                    g_director_ui->settings().trace_logging);
    return true;
  } catch (const std::exception &error) {
    SKSE::log::error("Director overlay setup failed: {}", error.what());
    return false;
  } catch (...) {
    SKSE::log::error(
        "Director overlay setup failed with an unknown exception.");
    return false;
  }
}
} // namespace skyrim_cinema
