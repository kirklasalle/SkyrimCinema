#include "dx11_overlay.h"
#include "director_ui.h"
#include "skyrim_scene_bridge.h"
#include "skyrim_cinema/key_conflicts.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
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
std::atomic<bool> g_logged_first_wndproc{false};
std::atomic<bool> g_logged_first_present{false};
std::atomic<bool> g_logged_first_panel_render{false};
std::atomic<bool> g_logged_first_mouse_click{false};
std::atomic<bool> g_logged_first_text_char{false};
std::atomic<std::int64_t> g_last_toggle_ms{0};

HWND g_hwnd{nullptr};
bool g_hwnd_is_unicode{false};
WNDPROC g_orig_wndproc{nullptr};
PresentFn g_orig_present{nullptr};
Present1Fn g_orig_present1{nullptr};
ResizeBuffersFn g_orig_resize_buffers{nullptr};

ID3D11Device *g_device{nullptr};
ID3D11DeviceContext *g_context{nullptr};
ID3D11RenderTargetView *g_main_rtv{nullptr};
UINT g_backbuffer_width{0};
UINT g_backbuffer_height{0};
bool g_imgui_initialized{false};
bool g_imgui_focused{false};
bool g_saved_ignore_km{false};

std::array<bool, 256> g_prev_vk_down{};
std::array<bool, 3> g_prev_mouse_down{};
std::array<double, 256> g_key_hold_sec{};
std::array<double, 256> g_key_repeat_accum{};

std::chrono::steady_clock::time_point g_last_frame{};
std::chrono::steady_clock::time_point g_imgui_start{};

DirectorUI g_director_ui;
SkyrimSceneBridge g_scene_bridge;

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

std::vector<GameKeyBinding> collect_live_skyrim_control_map() {
  std::vector<GameKeyBinding> bindings;
  try {
    if (const auto *control_map = RE::ControlMap::GetSingleton();
        control_map != nullptr) {
      static constexpr std::array<
          std::pair<RE::ControlMap::InputContextID, const char *>, 4>
          kContexts = {{
              {RE::ControlMap::InputContextID::kGameplay, "Gameplay"},
              {RE::ControlMap::InputContextID::kMenuMode, "MenuMode"},
              {RE::ControlMap::InputContextID::kTFCMode, "TFCMode"},
              {RE::ControlMap::InputContextID::kConsole, "Console"},
          }};
      for (const auto &[ctx_id, ctx_name] : kContexts) {
        if (const auto *ctx = control_map->GetInputContext(ctx_id);
            ctx != nullptr) {
          const auto &kbd = ctx->deviceMappings[RE::INPUT_DEVICE::kKeyboard];
          for (const auto &mapping : kbd) {
            if (mapping.inputKey == RE::ControlMap::kInvalid) {
              continue;
            }
            const std::uint32_t vk = dinput_scancode_to_vk(mapping.inputKey);
            if (vk != 0 && !mapping.eventID.empty()) {
              bindings.push_back(
                  GameKeyBinding{vk, ctx_name, mapping.eventID.c_str()});
            }
          }
        }
      }
    }
  } catch (const std::exception &error) {
    SKSE::log::warn("ControlMap introspection fallback: {}", error.what());
  } catch (...) {
  }
  if (bindings.empty()) {
    bindings = default_skyrim_control_map();
  }
  return bindings;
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
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (first_shutdown) {
      g_scene_bridge.release_camera_now();
      g_director_ui.shutdown();
      if (g_imgui_initialized) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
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
    if (unsubclass_hwnd && g_hwnd != nullptr && g_orig_wndproc != nullptr) {
      if (g_hwnd_is_unicode) {
        SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_orig_wndproc));
      } else {
        SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_orig_wndproc));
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

void set_panel_open(bool open, const char *source) noexcept {
  const bool was_open = g_panel_open.exchange(open);
  if (was_open == open) {
    return;
  }
  g_director_ui.sync_panel_flag(open);
  if (open) {
    ClipCursor(nullptr);
  } else {
    std::lock_guard<std::mutex> char_lock(g_char_mutex);
    g_pending_chars.clear();
  }
  bool saved_km = g_saved_ignore_km;
  try {
    if (auto *control_map = RE::ControlMap::GetSingleton();
        control_map != nullptr) {
      auto &data = control_map->GetRuntimeData();
      if (open) {
        g_saved_ignore_km = data.ignoreKeyboardMouse;
        saved_km = g_saved_ignore_km;
        data.ignoreKeyboardMouse = true;
      } else {
        data.ignoreKeyboardMouse = g_saved_ignore_km;
      }
    }
  } catch (const std::exception &error) {
    SKSE::log::error("set_panel_open ControlMap error: {}", error.what());
  } catch (...) {
    SKSE::log::error("set_panel_open ControlMap unknown error.");
  }
  SKSE::log::trace(
      "Panel state changed: {} -> {} (source={}, saved_ignore_km={}).",
      was_open, open, source, saved_km);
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

bool is_skyrim_typing_active(std::int8_t *out_text_entry = nullptr,
                             bool *out_console = nullptr) noexcept {
  std::int8_t text_entry = 0;
  bool console_open = false;
  try {
    if (const auto *control_map = RE::ControlMap::GetSingleton();
        control_map != nullptr) {
      text_entry = control_map->GetRuntimeData().textEntryCount;
    }
    if (auto *ui = RE::UI::GetSingleton(); ui != nullptr) {
      console_open = ui->IsMenuOpen("Console");
    }
  } catch (...) {
  }
  if (out_text_entry != nullptr) {
    *out_text_entry = text_entry;
  }
  if (out_console != nullptr) {
    *out_console = console_open;
  }
  return text_entry > 0 || console_open;
}

bool is_key_down_vk(int vk) noexcept {
  return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void inject_imgui_inputs_from_win32(const std::array<bool, 256> &cur_vk_down,
                                    bool panel_open, double dt) noexcept {
  if (!g_imgui_initialized || g_hwnd == nullptr) {
    return;
  }
  ImGuiIO &io = ImGui::GetIO();

  const bool focused = (panel_open && GetForegroundWindow() == g_hwnd);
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

  const int wy = g_pending_wheel_y.exchange(0, std::memory_order_relaxed);
  const int wx = g_pending_wheel_x.exchange(0, std::memory_order_relaxed);
  if (wx != 0 || wy != 0) {
    io.AddMouseWheelEvent(
        static_cast<float>(wx) / static_cast<float>(WHEEL_DELTA),
        static_cast<float>(wy) / static_cast<float>(WHEEL_DELTA));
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

void poll_inputs_in_present(const std::array<bool, 256> &cur_vk_down) noexcept {
  if (g_hwnd == nullptr || GetForegroundWindow() != g_hwnd) {
    g_prev_vk_down.fill(false);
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
  const bool panel_open = g_panel_open.load();
  const bool want_text_input =
      g_imgui_initialized ? ImGui::GetIO().WantTextInput : false;

  if (panel_open && g_director_ui.is_rebinding_hotkey()) {
    if (rising_edge(VK_ESCAPE)) {
      g_director_ui.handle_hotkey_rebind(VK_ESCAPE, shift, ctrl, alt);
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
        g_director_ui.handle_hotkey_rebind(vk, shift, ctrl, alt);
        break;
      }
    }
    g_prev_vk_down = cur_vk_down;
    return;
  }

  std::int8_t text_entry = 0;
  bool console_open = false;
  const bool typing_active =
      is_skyrim_typing_active(&text_entry, &console_open);

  const auto &settings = g_director_ui.settings();
  const auto &toggle_hk = settings.toggle_hotkey;
  if (toggle_hk.enabled && is_supported_hotkey_vk(toggle_hk.vk_code) &&
      rising_edge(toggle_hk.vk_code) &&
      matches_hotkey(toggle_hk, toggle_hk.vk_code, shift, ctrl, alt)) {
    if (panel_open || !typing_active) {
      try_toggle_panel("PresentPoll");
    } else {
      SKSE::log::trace("Present poll toggle ignored: typing active "
                       "(textEntryCount={}, console={}).",
                       static_cast<int>(text_entry), console_open);
    }
  }

  if (panel_open && !want_text_input && rising_edge(VK_ESCAPE)) {
    set_panel_open(false, "PresentPollEsc");
  }

  // Global Shift+Key recording transport hotkeys (work during gameplay OR in
  // panel when not typing).
  if (!typing_active && !(panel_open && want_text_input)) {
    if (settings.rec_start_hotkey.enabled &&
        rising_edge(settings.rec_start_hotkey.vk_code) &&
        matches_hotkey(settings.rec_start_hotkey,
                       settings.rec_start_hotkey.vk_code, shift, ctrl, alt)) {
      (void)g_director_ui.start_recording({});
    } else if (settings.rec_stop_hotkey.enabled &&
               rising_edge(settings.rec_stop_hotkey.vk_code) &&
               matches_hotkey(settings.rec_stop_hotkey,
                              settings.rec_stop_hotkey.vk_code, shift, ctrl,
                              alt)) {
      (void)g_director_ui.stop_recording(false);
    } else if (settings.rec_pause_hotkey.enabled &&
               rising_edge(settings.rec_pause_hotkey.vk_code) &&
               matches_hotkey(settings.rec_pause_hotkey,
                              settings.rec_pause_hotkey.vk_code, shift, ctrl,
                              alt)) {
      (void)g_director_ui.toggle_recording_pause();
    }
  }

  // In-panel Scope B NLE shortcuts when user is not typing into a text box.
  if (panel_open && !want_text_input) {
    static constexpr std::array<std::uint32_t, 21> kNleVks = {
        'J',    'K',      'L',      VK_SPACE, VK_LEFT,   VK_RIGHT, VK_HOME,
        VK_END, VK_OEM_4, VK_OEM_6, 'I',      'O',       'A',      'C',
        '1',    '2',      '3',      '4',      VK_DELETE, 'Z',      'Y'};
    for (const auto vk : kNleVks) {
      if (rising_edge(vk)) {
        g_director_ui.handle_nle_keydown(vk, ctrl, k_held, false);
      }
    }
    if (ctrl && rising_edge('D')) {
      g_director_ui.handle_nle_keydown('D', true, k_held, false);
    }
    if (ctrl && rising_edge('S')) {
      g_director_ui.handle_nle_keydown('S', true, k_held, false);
    }
  }

  g_prev_vk_down = cur_vk_down;
}

LRESULT call_original_wndproc(HWND hwnd, UINT msg, WPARAM wparam,
                              LPARAM lparam) {
  return g_hwnd_is_unicode
             ? CallWindowProcW(g_orig_wndproc, hwnd, msg, wparam, lparam)
             : CallWindowProcA(g_orig_wndproc, hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK hooked_wndproc(HWND hwnd, UINT msg, WPARAM wparam,
                                LPARAM lparam) {
  try {
    if (!g_logged_first_wndproc.exchange(true)) {
      SKSE::log::trace("First WndProc message observed: hwnd={:p}, msg=0x{:X}.",
                       static_cast<const void *>(hwnd), msg);
    }

    if (msg == WM_CLOSE || msg == WM_DESTROY) {
      WNDPROC saved_orig = g_orig_wndproc;
      const bool unicode = g_hwnd_is_unicode;
      shutdown_overlay_resources(msg == WM_DESTROY);
      return unicode ? CallWindowProcW(saved_orig, hwnd, msg, wparam, lparam)
                     : CallWindowProcA(saved_orig, hwnd, msg, wparam, lparam);
    }

    if (msg == WM_KILLFOCUS ||
        (msg == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)) {
      set_panel_open(false, "WindowFocusLost");
      return call_original_wndproc(hwnd, msg, wparam, lparam);
    }

    if (g_panel_open.load()) {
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
      if (msg == WM_CHAR) {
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
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  apply_charcoal_style();

  const bool win32_ok = ImGui_ImplWin32_Init(g_hwnd);
  const bool dx11_ok = ImGui_ImplDX11_Init(g_device, g_context);
  g_last_frame = std::chrono::steady_clock::now();
  g_imgui_start = g_last_frame;
  g_imgui_initialized = win32_ok && dx11_ok;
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
    ensure_imgui_initialized(swap_chain);
    ensure_render_target(swap_chain);

    bool req_open = false;
    if (g_director_ui.consume_requested_panel_open(req_open)) {
      set_panel_open(req_open, "ConsoleScc");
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

    if (g_imgui_initialized && g_main_rtv != nullptr) {
      // Capture clean Skyrim backbuffer BEFORE drawing ImGui HUD / Director Panel!
      g_director_ui.capture_backbuffer_if_recording(
          g_device, g_context, swap_chain, g_backbuffer_width, g_backbuffer_height);
      g_director_ui.tick_recording(dt);
      g_director_ui.tick_scene_bridge(g_scene_bridge);

      const bool panel_open = g_panel_open.load();
      const bool show_startup_toast =
          (!panel_open && since_start >= 0.0 && since_start <= 8.0);
      const bool hud_needs_frame =
          g_director_ui.storage_status().health != StorageHealth::ok;

      if (panel_open) {
        g_director_ui.upload_preview_texture(g_device, g_context);
      }

      ImGui_ImplDX11_NewFrame();
      ImGui_ImplWin32_NewFrame();
      ImGuiIO &io = ImGui::GetIO();
      if (io.DisplaySize.x <= 0.0F || io.DisplaySize.y <= 0.0F) {
        io.DisplaySize = ImVec2(
            static_cast<float>(std::max<UINT>(g_backbuffer_width, 1280U)),
            static_cast<float>(std::max<UINT>(g_backbuffer_height, 720U)));
      }
      inject_imgui_inputs_from_win32(cur_vk_down, panel_open, dt);
      io.MouseDrawCursor = panel_open;
      ImGui::NewFrame();

      g_director_ui.render_hud_strip();

      if (panel_open) {
        bool open = true;
        g_director_ui.render(open, dt);
        g_director_ui.render_popout_monitor();
        if (!open) {
          set_panel_open(false, "ImGuiCloseButton");
        }
      } else if (show_startup_toast && !hud_needs_frame) {
        ImGui::SetNextWindowPos(ImVec2(16.0F, 64.0F), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.75F);
        constexpr ImGuiWindowFlags kToastFlags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##SkyrimCinemaReadyToast", nullptr, kToastFlags)) {
          ImGui::Text(
              "Skyrim Cinema Ready  |  Panel: %s  |  Rec: %s  |  Console: "
              "scchelp",
              format_hotkey(g_director_ui.settings().toggle_hotkey).c_str(),
              format_hotkey(g_director_ui.settings().rec_start_hotkey).c_str());
        }
        ImGui::End();
      }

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
        g_context->OMGetRenderTargets(1, &prev_rtv, &prev_dsv);
        g_context->OMSetRenderTargets(1, &g_main_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(draw_data);
        g_context->OMSetRenderTargets(1, &prev_rtv, prev_dsv);
        if (prev_rtv != nullptr) {
          prev_rtv->Release();
        }
        if (prev_dsv != nullptr) {
          prev_dsv->Release();
        }
      }
    }

    poll_inputs_in_present(cur_vk_down);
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
  return g_orig_present(swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE
hooked_present1(IDXGISwapChain1 *swap_chain, UINT sync_interval, UINT flags,
                const DXGI_PRESENT_PARAMETERS *present_params) {
  render_overlay_frame(swap_chain, "Present1");
  return g_orig_present1(swap_chain, sync_interval, flags, present_params);
}

HRESULT STDMETHODCALLTYPE hooked_resize_buffers(IDXGISwapChain *swap_chain,
                                                UINT buffer_count, UINT width,
                                                UINT height,
                                                DXGI_FORMAT new_format,
                                                UINT swap_chain_flags) {
  if (g_shutdown_done.load()) {
    return g_orig_resize_buffers(swap_chain, buffer_count, width, height,
                                 new_format, swap_chain_flags);
  }
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    SKSE::log::trace("ResizeBuffers called: {}x{}.", width, height);
    g_director_ui.on_resize_buffers();
    release_render_target();
  } catch (const std::exception &error) {
    SKSE::log::error("Exception in hooked_resize_buffers: {}", error.what());
  } catch (...) {
  }
  return g_orig_resize_buffers(swap_chain, buffer_count, width, height,
                               new_format, swap_chain_flags);
}

bool patch_vtable_slot(void **vtable, std::size_t slot, void *replacement,
                       void **original) noexcept {
  DWORD old_protect = 0;
  if (!VirtualProtect(&vtable[slot], sizeof(void *), PAGE_EXECUTE_READWRITE,
                      &old_protect)) {
    return false;
  }
  *original = vtable[slot];
  vtable[slot] = replacement;
  DWORD dummy = 0;
  VirtualProtect(&vtable[slot], sizeof(void *), old_protect, &dummy);
  return true;
}
} // namespace

SccResult dispatch_scc_from_console(std::string_view command_line) {
  try {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    return execute_scc_command(command_line, g_director_ui);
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
    g_director_ui.initialize(ini_path, profiles_dir, default_export_dir,
                             default_takes_dir);
    g_director_ui.set_controlmap_rescan_callback(
        &collect_live_skyrim_control_map);
    auto live_bindings = collect_live_skyrim_control_map();
    SKSE::log::info(
        "Scanned {} Skyrim ControlMap keyboard bindings for conflict checks.",
        live_bindings.size());
    g_director_ui.set_game_key_bindings(std::move(live_bindings));

    if (auto logger = spdlog::default_logger()) {
      const auto level = g_director_ui.settings().trace_logging
                             ? spdlog::level::trace
                             : spdlog::level::info;
      logger->set_level(level);
      logger->flush_on(level);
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
    void *orig_present_ptr = nullptr;
    void *orig_resize_ptr = nullptr;
    if (!patch_vtable_slot(vtable, 8, reinterpret_cast<void *>(&hooked_present),
                           &orig_present_ptr) ||
        !patch_vtable_slot(vtable, 13,
                           reinterpret_cast<void *>(&hooked_resize_buffers),
                           &orig_resize_ptr)) {
      SKSE::log::error(
          "Failed to patch IDXGISwapChain vtable for Director overlay.");
      return false;
    }
    g_orig_present = reinterpret_cast<PresentFn>(orig_present_ptr);
    g_orig_resize_buffers = reinterpret_cast<ResizeBuffersFn>(orig_resize_ptr);
    SKSE::log::trace(
        "Patched IDXGISwapChain vtable {:p}: Present={}, ResizeBuffers={}.",
        static_cast<const void *>(vtable), orig_present_ptr, orig_resize_ptr);

    IDXGISwapChain1 *swap_chain1 = nullptr;
    if (SUCCEEDED(swap_chain->QueryInterface(
            __uuidof(IDXGISwapChain1),
            reinterpret_cast<void **>(&swap_chain1))) &&
        swap_chain1 != nullptr) {
      void **vtable1 = *reinterpret_cast<void ***>(swap_chain1);
      void *orig_present1_ptr = nullptr;
      if (patch_vtable_slot(vtable1, 22,
                            reinterpret_cast<void *>(&hooked_present1),
                            &orig_present1_ptr)) {
        g_orig_present1 = reinterpret_cast<Present1Fn>(orig_present1_ptr);
        SKSE::log::trace("Patched IDXGISwapChain1::Present1={}.",
                         orig_present1_ptr);
      }
      swap_chain1->Release();
    }

    SetLastError(0);
    const LONG_PTR prev =
        g_hwnd_is_unicode
            ? SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC,
                                reinterpret_cast<LONG_PTR>(&hooked_wndproc))
            : SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC,
                                reinterpret_cast<LONG_PTR>(&hooked_wndproc));
    if (prev == 0 && GetLastError() != 0) {
      SKSE::log::error(
          "Failed to subclass Skyrim HWND for input (Win32 error {}).",
          GetLastError());
      return false;
    }
    g_orig_wndproc = reinterpret_cast<WNDPROC>(prev);
    SKSE::log::trace("Subclassed HWND {:p} (unicode={}, orig WndProc={:p}).",
                     static_cast<const void *>(g_hwnd), g_hwnd_is_unicode,
                     reinterpret_cast<const void *>(g_orig_wndproc));

    g_installed.store(true);
    SKSE::log::info("Director overlay installed. Toggle: {}, RecStart: {}, "
                    "RecPause: {}, RecStop: {}, TraceLogging: {}.",
                    format_hotkey(g_director_ui.settings().toggle_hotkey),
                    format_hotkey(g_director_ui.settings().rec_start_hotkey),
                    format_hotkey(g_director_ui.settings().rec_pause_hotkey),
                    format_hotkey(g_director_ui.settings().rec_stop_hotkey),
                    g_director_ui.settings().trace_logging);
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
