// txkpc_helper.cpp - the collection's helper inside TxK's 2015 PC beta (the January 2015 TxK VR demo, run in 2D by
// Frogacuda's TxKLauncher: github.com/Frogacuda/TxK-VR-Demo-OpenXR-and-2D-Mod).
//
// Built 32-bit as xinput1_3.dll; the collection's launcher copies it into the patched game copy (userdata\txk_pc\Game)
// before it starts TxKLauncher, which leaves files of its own there alone. The game imports only XInputGetState from
// XInput; this DLL forwards XInput to the system DLL and adds, in monitor mode (TxK-Desktop.exe; in VR -
// TxK-Stereo-Capture.exe - it only forwards):
//  - the collection's settings menu (menu.cpp) on Back: drawn over the game's last picture from a hook on the swap
//    chain's Present (its vtable, found through a throwaway swap chain), with SDL's software renderer into a texture.
//    While it is open the game waits inside Present: it is paused whatever it was doing.
//  - the button bindings (controls.cpp, settings bind_*); the game's own Back (options on the title, mode change on the
//    level select, quit from pause) is on LB by default, and its prompts say so (patched in memory).
//  - the first connected pad in any XInput slot (the game reads slot 1 only).
//  - the collection's volume: master x even loudness x the menu's Volume, as FMOD's master volume (the FMOD system is
//    caught at FMOD_System_Create through the exe's import table).
// Settings: <userdata>\txkpc_settings.txt, userdata being two folders up from the game (userdata\txk_pc\Game). Halo and
// game speed there are read by the launcher at the next start (TxKLauncher --halo / --gameplay-hz).
// Log: txkpc_helper.log next to the game.
// Tests: TXKPC_TEST="<present>:<button>[:<presents held>],..." presses pad buttons (a b x y lb rb lt rt start back ls
// rs up down left right; stl / str the left stick left / right) at that Present count (counting the menu's frames too); TXKPC_SHOT="<present>:<file.bmp>,..."
// saves the picture as presented then.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
// (its function declarations renamed: this DLL defines those names itself, as exports)
#define XInputGetState XInputGetState_decl
#define XInputSetState XInputSetState_decl
#define XInputGetCapabilities XInputGetCapabilities_decl
#define XInputEnable XInputEnable_decl
#define XInputGetBatteryInformation XInputGetBatteryInformation_decl
#define XInputGetKeystroke XInputGetKeystroke_decl
#include <xinput.h>
#include <intrin.h>
#undef XInputGetState
#undef XInputSetState
#undef XInputGetCapabilities
#undef XInputEnable
#undef XInputGetBatteryInformation
#undef XInputGetKeystroke

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

#include "../controls.h"
#include "../menu.h"
#include "../settings.h"
#include "../volume.h"
#include "overlay_ps.h"
#include "overlay_vs.h"

namespace fs = std::filesystem;
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

const char kDefaults[] =
    "# TxK 2015 PC beta: the collection's settings (its menu: Back on the pad).\n"
    "\n"
    "# The game's sound level in the collection, 0 .. 1.5 (with the launcher's master volume and even loudness).\n"
    "volume = 1\n"
    "\n"
    "# Read by the launcher when it starts the game: the halo round the shots and the ship (t4k = the Tempest 4000\n"
    "# halo Frogacuda's launcher uses, original = the 2015 demo's own dot); the game's speed in ticks per second\n"
    "# (60 = as made; 75 = 25% faster, for 75 Hz VR headsets).\n"
    "halo = t4k\n"
    "gameplay_hz = 60\n"
    "\n"
    "# The camera: 1 = the PS Vita's (the claw stays on screen on big webs; a screen narrower than 16:9 sees as wide),\n"
    "# 0 = the 2015 demo's own (made for VR: the picture sits higher). Field of view in degrees (35 .. 80; d-pad up /\n"
    "# down changes it in play), 45 = as made, 40 = the default (owner's choice).\n"
    "camera_follow = 1\n"
    "fov = 40\n"
    "# The camera moves just enough to keep the claw this far (% of the screen) from the edges; 0 = off.\n"
    "claw_margin = 5\n"
    "# The score / lives / level texts this far (% of the screen) from the edges, at any field of view; 0 = as made.\n"
    "hud_edge = 10\n"
    "\n"
    "# Your name on the high-score boards (at most 16 letters / digits / space - . ! & _); empty = the game's\n"
    "# \"last-logged\". Its rows named \"last-logged\" or the previous name (high_score_name, kept by the helper) take it.\n"
    "player_name =\n"
    "\n"
    "# Save states (1 = on; read at the game's start: 0 runs the game exactly as without them); the menu's slot, 1 .. 5\n"
    "# (files: userdata\\states\\txkpc_slotN.state).\n"
    "txkpc_states = 1\n"
    "state_slot = 1\n";

FILE* g_log = nullptr;
void Log(const char* fmt, ...) {
  if (!g_log) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fflush(g_log);
}

// The process's address space (32-bit, 2 GB unless large address aware): free in all, the largest free block.
std::string AddressSpace() {
  size_t free_total = 0, largest = 0;
  MEMORY_BASIC_INFORMATION mi{};
  for (uintptr_t a = 0x10000; a < 0xFFFF0000u; a = uintptr_t(mi.BaseAddress) + mi.RegionSize) {
    if (!VirtualQuery(reinterpret_cast<void*>(a), &mi, sizeof(mi))) break;
    if (mi.State == MEM_FREE) {
      free_total += mi.RegionSize;
      largest = std::max<size_t>(largest, mi.RegionSize);
    }
    if (uintptr_t(mi.BaseAddress) + mi.RegionSize <= a) break;
  }
  char b[96];
  std::snprintf(b, sizeof(b), "address space free %zu MB, largest block %zu MB", free_total >> 20, largest >> 20);
  return b;
}

// ---- the system XInput ----
HMODULE g_real = nullptr;
FARPROC Real(const char* name) {
  if (!g_real) {
    wchar_t sys[MAX_PATH], path[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    swprintf(path, MAX_PATH, L"%s\\xinput1_3.dll", sys);
    g_real = LoadLibraryW(path);
    if (!g_real) {   // (Windows without the DirectX 2010 runtime: the built-in one)
      swprintf(path, MAX_PATH, L"%s\\xinput1_4.dll", sys);
      g_real = LoadLibraryW(path);
    }
  }
  return g_real ? GetProcAddress(g_real, name) : nullptr;
}
using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
GetStateFn RealGetState() {
  static auto f = reinterpret_cast<GetStateFn>(Real("XInputGetState"));
  return f;
}

bool g_active = false;   // monitor mode (TxK-Desktop.exe): the menu etc.; else only forwarding
// VR (TxK-Stereo-Capture.exe; a player, 2026-12-06: no DualSense / DS4 in VR): only the pad - XInput pads as they
// are, else PlayStation / other pads through SDL (ReadSdlPad), pad 1 always reported connected (the game asks once).
// No menu, bindings, save states or hooks (his bridge recentres on LB; the menu could not be seen in the headset).
bool g_vr_pads = false;
fs::path g_udir;
uint64_t g_presents = 0;   // Present calls (the game's and the menu's)

// ---- test input / shots ----
struct TestPress { uint64_t at, len; WORD button; bool lt, rt; SHORT lx = 0; };
std::vector<TestPress> g_test;
struct TestShot { uint64_t at; std::string file; };
std::vector<TestShot> g_shots;

void ParseTests() {
  if (const char* t = std::getenv("TXKPC_TEST")) {
    std::string s = t;
    size_t p = 0;
    while (p < s.size()) {
      size_t e = s.find(',', p);
      if (e == std::string::npos) e = s.size();
      const std::string item = s.substr(p, e - p);
      p = e + 1;
      const size_t c1 = item.find(':');
      if (c1 == std::string::npos) continue;
      const size_t c2 = item.find(':', c1 + 1);
      const std::string name = item.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
      TestPress tp{std::strtoull(item.c_str(), nullptr, 10), c2 == std::string::npos ? 6 : std::strtoull(item.c_str() + c2 + 1, nullptr, 10), 0, false, false};
      static const struct { const char* n; WORD b; } kNames[] = {
          {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X}, {"y", XINPUT_GAMEPAD_Y},
          {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER}, {"start", XINPUT_GAMEPAD_START},
          {"back", XINPUT_GAMEPAD_BACK}, {"ls", XINPUT_GAMEPAD_LEFT_THUMB}, {"rs", XINPUT_GAMEPAD_RIGHT_THUMB},
          {"up", XINPUT_GAMEPAD_DPAD_UP}, {"down", XINPUT_GAMEPAD_DPAD_DOWN}, {"left", XINPUT_GAMEPAD_DPAD_LEFT},
          {"right", XINPUT_GAMEPAD_DPAD_RIGHT}};
      for (const auto& k : kNames)
        if (name == k.n) tp.button = k.b;
      tp.lt = name == "lt";
      tp.rt = name == "rt";
      if (name == "stl") tp.lx = -32767;   // the left stick held left / right
      if (name == "str") tp.lx = 32767;
      g_test.push_back(tp);
      Log("test press: %llu %s (%04x) for %llu\n", (unsigned long long)tp.at, name.c_str(), tp.button,
          (unsigned long long)tp.len);
    }
  }
  if (const char* t = std::getenv("TXKPC_SHOT")) {
    std::string s = t;
    size_t p = 0;
    while (p < s.size()) {
      size_t e = s.find(',', p);
      if (e == std::string::npos) e = s.size();
      const std::string item = s.substr(p, e - p);
      p = e + 1;
      const size_t c = item.find(':');
      if (c != std::string::npos) g_shots.push_back({std::strtoull(item.c_str(), nullptr, 10), item.substr(c + 1)});
    }
  }
}

// The pad now: the first connected one (any slot), with the test presses. False: none (and no test).
// ---- other pads: PlayStation (DualSense, DualShock 4), Switch Pro and the like, through SDL's HIDAPI drivers, read as
// an Xbox pad (the game knows only XInput). Only when no XInput pad is connected. Only HIDAPI: SDL's XInput / RawInput
// (XInput pads are read above), DirectInput and Windows.Gaming.Input stay off - DirectInput and WGI would initialise
// COM on the game's thread.
SDL_Gamepad* g_sdl_pad = nullptr;
bool g_sdl_tried = false, g_sdl_ok = false;
// SDL starts at the first Present, after the save states' start-up baseline, whatever pads there are: started earlier
// (at the first XInput call) it loaded Windows DLLs before the game's own, which then came at other places - a state
// from a session without it was full of stale DLL pointers (crash in the bridge DLL, 2026-12-04). Started at one fixed
// point every session places everything alike.
bool g_sdl_start = false;
uint64_t g_sdl_update = 0, g_sdl_scan = 0;

bool ReadSdlPad(XINPUT_GAMEPAD* g) {
  if (!g_sdl_start) return false;
  if (!g_sdl_tried) {
    g_sdl_tried = true;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // (the game's window is not SDL's)
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    g_sdl_ok = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (g_sdl_ok) {
      SDL_SetGamepadEventsEnabled(false);   // (read directly; no event queue to empty)
      SDL_SetJoystickEventsEnabled(false);
    }
    Log("SDL gamepads (HIDAPI): %s\n", g_sdl_ok ? "on" : SDL_GetError());
  }
  if (!g_sdl_ok) return false;
  const uint64_t now = SDL_GetTicksNS();
  if (now - g_sdl_update >= 2000000ull) {   // (the game and the menu ask several times a frame)
    g_sdl_update = now;
    SDL_UpdateGamepads();
  }
  if (g_sdl_pad && !SDL_GamepadConnected(g_sdl_pad)) {
    Log("SDL pad gone\n");
    SDL_CloseGamepad(g_sdl_pad);
    g_sdl_pad = nullptr;
  }
  if (!g_sdl_pad && now - g_sdl_scan >= 500000000ull) {   // (look for one twice a second)
    g_sdl_scan = now;
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
      if (n > 0 && (g_sdl_pad = SDL_OpenGamepad(ids[0])) != nullptr)
        Log("SDL pad: %s\n", SDL_GetGamepadName(g_sdl_pad) ? SDL_GetGamepadName(g_sdl_pad) : "?");
      SDL_free(ids);
    }
  }
  if (!g_sdl_pad) return false;
  auto b = [](SDL_GamepadButton x) { return SDL_GetGamepadButton(g_sdl_pad, x); };
  WORD w = 0;
  if (b(SDL_GAMEPAD_BUTTON_SOUTH)) w |= XINPUT_GAMEPAD_A;   // (by position: Cross on PlayStation = A)
  if (b(SDL_GAMEPAD_BUTTON_EAST)) w |= XINPUT_GAMEPAD_B;
  if (b(SDL_GAMEPAD_BUTTON_WEST)) w |= XINPUT_GAMEPAD_X;
  if (b(SDL_GAMEPAD_BUTTON_NORTH)) w |= XINPUT_GAMEPAD_Y;
  if (b(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) w |= XINPUT_GAMEPAD_LEFT_SHOULDER;
  if (b(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) w |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
  if (b(SDL_GAMEPAD_BUTTON_START)) w |= XINPUT_GAMEPAD_START;
  if (b(SDL_GAMEPAD_BUTTON_BACK) || b(SDL_GAMEPAD_BUTTON_TOUCHPAD)) w |= XINPUT_GAMEPAD_BACK;   // Create / touchpad
  if (b(SDL_GAMEPAD_BUTTON_LEFT_STICK)) w |= XINPUT_GAMEPAD_LEFT_THUMB;
  if (b(SDL_GAMEPAD_BUTTON_RIGHT_STICK)) w |= XINPUT_GAMEPAD_RIGHT_THUMB;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_UP)) w |= XINPUT_GAMEPAD_DPAD_UP;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) w |= XINPUT_GAMEPAD_DPAD_DOWN;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) w |= XINPUT_GAMEPAD_DPAD_LEFT;
  if (b(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) w |= XINPUT_GAMEPAD_DPAD_RIGHT;
  g->wButtons = w;
  static WORD logged = 0;
  static int changes = 0;
  if (w != logged && changes < 40) {   // (the first presses in the log: does the pad reach the game?)
    logged = w;
    ++changes;
    Log("SDL pad buttons %04x (present %llu)\n", w, (unsigned long long)g_presents);
  }
  auto axis = [](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(g_sdl_pad, a)); };
  auto trig = [&](SDL_GamepadAxis a) { return BYTE(std::clamp(axis(a), 0, 32767) * 255 / 32767); };
  auto up = [&](SDL_GamepadAxis a) { return SHORT(std::clamp(-axis(a), -32768, 32767)); };   // (SDL: down is +)
  g->bLeftTrigger = trig(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
  g->bRightTrigger = trig(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
  g->sThumbLX = SHORT(axis(SDL_GAMEPAD_AXIS_LEFTX));
  g->sThumbLY = up(SDL_GAMEPAD_AXIS_LEFTY);
  g->sThumbRX = SHORT(axis(SDL_GAMEPAD_AXIS_RIGHTX));
  g->sThumbRY = up(SDL_GAMEPAD_AXIS_RIGHTY);
  return true;
}

bool ReadPad(XINPUT_STATE* st) {
  std::memset(st, 0, sizeof(*st));
  bool ok = false;
  if (GetStateFn f = RealGetState())
    for (DWORD i = 0; i < 4 && !ok; ++i)
      if ((ok = f(i, st) == ERROR_SUCCESS)) {
        // the first 60 changes in the log, like SDL's pads (Steam's virtual pad: what Steam Input sends)
        static WORD last = 0;
        static BYTE last_lt = 0, last_rt = 0;
        static int logged = 0;
        const BYTE lt = st->Gamepad.bLeftTrigger > 47, rt = st->Gamepad.bRightTrigger > 47;
        if ((st->Gamepad.wButtons != last || lt != last_lt || rt != last_rt) && logged < 60) {
          ++logged;
          Log("XInput pad %lu buttons %04x lt %d rt %d (present %llu)\n", i, st->Gamepad.wButtons, lt, rt,
              (unsigned long long)g_presents);
        }
        last = st->Gamepad.wButtons;
        last_lt = lt;
        last_rt = rt;
      }
  if (!ok && !std::getenv("TXKPC_NO_SDL_PADS")) {
    std::memset(st, 0, sizeof(*st));
    if ((ok = ReadSdlPad(&st->Gamepad))) st->dwPacketNumber = DWORD(SDL_GetTicksNS() / 1000000);
  }
  // (TXKPC_TEST_LATE=1: the test presses only from where SDL's pads start - a pad that comes late, like a DualSense)
  static const bool late = std::getenv("TXKPC_TEST_LATE") != nullptr;
  if (!g_test.empty() && !(late && !g_sdl_start)) {
    if (!ok) std::memset(st, 0, sizeof(*st));
    ok = true;
    for (const TestPress& t : g_test)
      if (g_presents >= t.at && g_presents < t.at + t.len) {
        st->Gamepad.wButtons |= t.button;
        if (t.lt) st->Gamepad.bLeftTrigger = 255;
        if (t.rt) st->Gamepad.bRightTrigger = 255;
        if (t.lx) st->Gamepad.sThumbLX = t.lx;
      }
  }
  return ok;
}

// ---- controls: the game's buttons as functions ----
enum Fn { kNone, kFire, kZap, kX, kY, kJump, kStart, kOptions, kHold, kFnCount };

// Held bits in controls:: order (a b x y lb rb lt rt start ls rs).
// Keyboard (controls:: keys, bound in the menu): no SDL window in here, so key states come from Windows - only while
// one of the game's windows has the focus. SDL scancodes (by key position) to Windows virtual keys.
int ScancodeToVk(SDL_Scancode k) {
  if (k >= SDL_SCANCODE_A && k <= SDL_SCANCODE_Z) return 'A' + (k - SDL_SCANCODE_A);
  if (k >= SDL_SCANCODE_1 && k <= SDL_SCANCODE_9) return '1' + (k - SDL_SCANCODE_1);
  if (k >= SDL_SCANCODE_F1 && k <= SDL_SCANCODE_F12) return VK_F1 + (k - SDL_SCANCODE_F1);
  if (k >= SDL_SCANCODE_KP_1 && k <= SDL_SCANCODE_KP_9) return VK_NUMPAD1 + (k - SDL_SCANCODE_KP_1);
  switch (k) {
    case SDL_SCANCODE_0: return '0';
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
    case SDL_SCANCODE_BACKSPACE: return VK_BACK;
    case SDL_SCANCODE_TAB: return VK_TAB;
    case SDL_SCANCODE_SPACE: return VK_SPACE;
    case SDL_SCANCODE_MINUS: return VK_OEM_MINUS;
    case SDL_SCANCODE_EQUALS: return VK_OEM_PLUS;
    case SDL_SCANCODE_LEFTBRACKET: return VK_OEM_4;
    case SDL_SCANCODE_RIGHTBRACKET: return VK_OEM_6;
    case SDL_SCANCODE_BACKSLASH: return VK_OEM_5;
    case SDL_SCANCODE_SEMICOLON: return VK_OEM_1;
    case SDL_SCANCODE_APOSTROPHE: return VK_OEM_7;
    case SDL_SCANCODE_GRAVE: return VK_OEM_3;
    case SDL_SCANCODE_COMMA: return VK_OEM_COMMA;
    case SDL_SCANCODE_PERIOD: return VK_OEM_PERIOD;
    case SDL_SCANCODE_SLASH: return VK_OEM_2;
    case SDL_SCANCODE_CAPSLOCK: return VK_CAPITAL;
    case SDL_SCANCODE_INSERT: return VK_INSERT;
    case SDL_SCANCODE_HOME: return VK_HOME;
    case SDL_SCANCODE_PAGEUP: return VK_PRIOR;
    case SDL_SCANCODE_DELETE: return VK_DELETE;
    case SDL_SCANCODE_END: return VK_END;
    case SDL_SCANCODE_PAGEDOWN: return VK_NEXT;
    case SDL_SCANCODE_RIGHT: return VK_RIGHT;
    case SDL_SCANCODE_LEFT: return VK_LEFT;
    case SDL_SCANCODE_DOWN: return VK_DOWN;
    case SDL_SCANCODE_UP: return VK_UP;
    case SDL_SCANCODE_KP_DIVIDE: return VK_DIVIDE;
    case SDL_SCANCODE_KP_MULTIPLY: return VK_MULTIPLY;
    case SDL_SCANCODE_KP_MINUS: return VK_SUBTRACT;
    case SDL_SCANCODE_KP_PLUS: return VK_ADD;
    case SDL_SCANCODE_KP_0: return VK_NUMPAD0;
    case SDL_SCANCODE_KP_PERIOD: return VK_DECIMAL;
    case SDL_SCANCODE_LCTRL: return VK_LCONTROL;
    case SDL_SCANCODE_LSHIFT: return VK_LSHIFT;
    case SDL_SCANCODE_LALT: return VK_LMENU;
    case SDL_SCANCODE_RCTRL: return VK_RCONTROL;
    case SDL_SCANCODE_RSHIFT: return VK_RSHIFT;
    case SDL_SCANCODE_RALT: return VK_RMENU;
    default: return 0;
  }
}
bool GameHasFocus() {
  DWORD pid = 0;
  const HWND w = GetForegroundWindow();
  return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}
bool WindowsKeyReader(SDL_Scancode k) {
  const int vk = ScancodeToVk(k);
  return vk && GameHasFocus() && (GetAsyncKeyState(vk) & 0x8000);
}

uint32_t HeldBits(const XINPUT_GAMEPAD& g) {
  const WORD w = g.wButtons;
  const bool on[controls::kButtonCount] = {
      (w & XINPUT_GAMEPAD_A) != 0, (w & XINPUT_GAMEPAD_B) != 0, (w & XINPUT_GAMEPAD_X) != 0,
      (w & XINPUT_GAMEPAD_Y) != 0, (w & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0, (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0,
      g.bLeftTrigger > 47, g.bRightTrigger > 47, (w & XINPUT_GAMEPAD_START) != 0,
      (w & XINPUT_GAMEPAD_LEFT_THUMB) != 0, (w & XINPUT_GAMEPAD_RIGHT_THUMB) != 0};
  uint32_t m = 0;
  for (int b = 0; b < controls::kButtonCount; ++b)
    if (on[b]) m |= 1u << b;
  return m;
}

namespace arena { extern bool g_on; }   // (arena.h, below)

fs::path SlotPath() {
  const int slot = std::clamp(int(settings::Num("state_slot", 1)), 1, 5);
  return g_udir / "states" / ("txkpc_slot" + std::to_string(slot) + ".state");
}

// "Empty", or when the slot's state was saved ("4 Dec 21:07").
std::string SlotInfo() {
  WIN32_FILE_ATTRIBUTE_DATA a;
  if (!GetFileAttributesExW(SlotPath().c_str(), GetFileExInfoStandard, &a)) return "Empty";
  FILETIME local;
  SYSTEMTIME t;
  if (!FileTimeToLocalFileTime(&a.ftLastWriteTime, &local) || !FileTimeToSystemTime(&local, &t)) return "Saved";
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char b[32];
  std::snprintf(b, sizeof(b), "%d %s %02d:%02d", t.wDay, kMonths[(t.wMonth + 11) % 12], t.wHour, t.wMinute);
  return b;
}

constexpr int kPlayerNameAction = menu::kGameAction;

void InstallMenu() {
  // Xbox buttons as the game has them; Back opens this menu, so the game's Back (options on the title, mode change on
  // the level select, quit from pause) moves to LB. The hold (the Vita's L) is the game's left trigger: its button map
  // (0x406230) makes LB a second Start (0x100 -> 0x2000, as Start 0x10), and LT past half is its bit 0x10 (0x40647a;
  // RT 0x20 = jump). Owner, 2026-12-04: sending LB for the hold made LT act as Start.
  //                                             a      b     x   y   lb        rb     lt     rt     start   ls     rs
  const int defaults[controls::kButtonCount] = {kFire, kZap, kX, kY, kOptions, kNone, kHold, kJump, kStart, kNone, kNone};
  controls::Setup({{"fire", "Fire / select (A)"}, {"zap", "Superzapper / back (B)"}, {"x", "X"},
                   {"y", "Y (quit on the title)"}, {"jump", "Jump (RT)"}, {"start", "Start / pause"},
                   {"options", "Options / mode (Back)"}, {"hold", "Hold (the game's LT)"}},
                  defaults);
  // Keys as the PS Vita TxK's (txk_menu.cpp): Z fire, X Superzapper, A / S the other two, W jump (R), Q hold (L),
  // Enter start, Tab options (Select).
  controls::SetupKeys({"Z", "X", "A", "S", "W", "Return", "Tab", "Q"});
  controls::SetKeyReader(&WindowsKeyReader);
  controls::KeyDown(SDL_SCANCODE_UNKNOWN);   // (reads the test switch CONTROLS_TEST_KEYS now, before the game's runtime)
  menu::SetAccent(80 / 255.f, 200 / 255.f, 1.f);   // TxK's launcher colour
  menu::Page p;
  p.Button("Resume", menu::kClose, true);
  p.Header("GAME");
  p.Choice("Volume", "volume", {"0", "0.25", "0.5", "0.75", "1", "1.25", "1.5"},
           {"Off", "25%", "50%", "75%", "100%", "125%", "150%"})->def_value = "1";
  p.Choice("Camera", "camera_follow", {"1", "0"}, {"PS Vita", "Original (VR demo)"});
  p.Choice("Field of view (d-pad up / down in play)", "fov", {"35", "40", "45", "50", "55", "60", "65", "70", "75", "80"},
           {"35", "40", "45 (as made)", "50", "55", "60", "65", "70", "75", "80"})->def_value = "40";
  p.Choice("Keep the claw in view", "claw_margin", {"5", "10", "0"}, {"5% from the edge", "10% from the edge", "Off"})
      ->def_value = "5";
  p.Choice("Score and lives", "hud_edge", {"15", "10", "5", "0"},
           {"15% from the edge", "10% from the edge", "5% from the edge", "As made"})
      ->def_value = "10";
  p.Text("Player name (high scores)", "player_name", "", 16, kPlayerNameAction);
  p.Choice("Halo (next start)", "halo", {"t4k", "original"}, {"Tempest 4000 (Frogacuda's)", "Original 2015 dot"});
  p.Choice("Game speed (next start)", "gameplay_hz", {"60", "75"}, {"Normal (60 ticks)", "Faster (75 ticks, VR)"});
  p.Header("SAVE STATES");
  if (arena::g_on) {
    p.Choice("Save slot", "state_slot", {"1", "2", "3", "4", "5"}, {"1", "2", "3", "4", "5"});
    p.Button("  Save state", menu::kSaveState)->slot_info = true;
    p.Button("  Load state", menu::kLoadState)->slot_info = true;
  }
  p.Choice("Save states (next start)", "txkpc_states", {"1", "0"}, {"On", "Off"});
  p.Header("CONTROLS");
  p.Binds();
  p.Header("");
  p.ResetAll();
  p.Button("Return to launcher", menu::kQuit, true);
  menu::SetPage("TxK 2015 PC BETA - SETTINGS", std::move(p));
  menu::SetSlotInfo(SlotInfo);
}

// ---- the game's XInput: bindings applied, Back held back for the menu ----
bool g_menu_request = false;   // Back pressed: the menu opens at the next Present
WORD g_prev_buttons = 0;       // the pad's buttons at the last Present (Back is looked for there: every frame, also
                               // when the game doesn't read the pad - on some title transitions it doesn't)
uint32_t g_latch = 0;          // buttons held when the menu closed: kept from the game until released
DWORD g_packet = 0;
XINPUT_GAMEPAD g_last_out{};

// The field of view on the d-pad (owner, 2026-12-04): in play, up widens it and down narrows it, 5 degrees a press,
// 35 .. 80 (the menu's choices); up / down are kept from the game then (it doesn't use them in play). Elsewhere -
// the title, the game's menus and its pause - they reach the game as before. The movement keys count as the d-pad.
constexpr double kFovMin = 35, kFovMax = 80, kFovStep = 5;
bool InPlayNow();
void FovOnDpad(XINPUT_GAMEPAD& g) {
  static WORD prev = 0;
  const WORD ud = g.wButtons & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN);
  if (!InPlayNow()) { prev = ud; return; }
  const WORD pressed = ud & ~prev;
  prev = ud;
  g.wButtons &= ~(XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN);
  const int dir = (pressed & XINPUT_GAMEPAD_DPAD_UP) ? 1 : (pressed & XINPUT_GAMEPAD_DPAD_DOWN) ? -1 : 0;
  if (!dir) return;
  const double was = std::clamp(settings::Num("fov", 40), kFovMin, kFovMax);
  const double now = std::clamp(std::round(was / kFovStep) * kFovStep + dir * kFovStep, kFovMin, kFovMax);
  if (now != was) settings::Save("fov", std::to_string(int(now)));
  menu::Toast("Field of view " + std::to_string(int(now)) + (now == 45 ? " (as made)" : ""), SDL_GetTicksNS());
}

DWORD GameState(XINPUT_STATE* out) {
  XINPUT_STATE st;
  // Pad 1 is always reported connected (idle without a pad): the game asks once at its start and, told "not
  // connected", never again - SDL's pads (a DualSense) come only after the first Present, so they never reached it
  // (owner, 2026-12-04). Also every session starts alike, pad or none (save states).
  if (!ReadPad(&st)) {
    static const bool old = std::getenv("TXKPC_TEST_OLD_CONNECT") != nullptr;   // (test: "not connected" as before)
    if (old) return ERROR_DEVICE_NOT_CONNECTED;
    std::memset(&st, 0, sizeof(st));
  }
  const WORD w = st.Gamepad.wButtons;
  uint32_t held = HeldBits(st.Gamepad) | controls::Held(nullptr);   // (pad + the keys bound in the menu)
  g_latch &= held;
  held &= ~g_latch;
  XINPUT_GAMEPAD g = st.Gamepad;
  g.wButtons = w & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT);
  g.bLeftTrigger = g.bRightTrigger = 0;
  if (g_menu_request) held = 0;
  if (controls::FnHeld(held, kFire)) g.wButtons |= XINPUT_GAMEPAD_A;
  if (controls::FnHeld(held, kZap)) g.wButtons |= XINPUT_GAMEPAD_B;
  if (controls::FnHeld(held, kX)) g.wButtons |= XINPUT_GAMEPAD_X;
  if (controls::FnHeld(held, kY)) g.wButtons |= XINPUT_GAMEPAD_Y;
  if (controls::FnHeld(held, kStart)) g.wButtons |= XINPUT_GAMEPAD_START;
  if (controls::FnHeld(held, kOptions)) g.wButtons |= XINPUT_GAMEPAD_BACK;
  if (controls::FnHeld(held, kJump)) g.bRightTrigger = 255;
  if (controls::FnHeld(held, kHold)) g.bLeftTrigger = 255;
  if (!g_menu_request) {   // the movement keys as the d-pad
    if (controls::DirHeld(controls::kUp)) g.wButtons |= XINPUT_GAMEPAD_DPAD_UP;
    if (controls::DirHeld(controls::kDown)) g.wButtons |= XINPUT_GAMEPAD_DPAD_DOWN;
    if (controls::DirHeld(controls::kLeft)) g.wButtons |= XINPUT_GAMEPAD_DPAD_LEFT;
    if (controls::DirHeld(controls::kRight)) g.wButtons |= XINPUT_GAMEPAD_DPAD_RIGHT;
  }
  if (!g_menu_request) FovOnDpad(g);
  if (std::memcmp(&g, &g_last_out, sizeof(g)) != 0) ++g_packet;
  g_last_out = g;
  out->dwPacketNumber = g_packet;
  out->Gamepad = g;
  return ERROR_SUCCESS;
}

// ---- the prompts: Back / Select -> LB (fixed strings in the exe, shortened in place) ----
void PatchPrompts() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const size_t size = nt->OptionalHeader.SizeOfImage;
  static const struct { const char* from; const char* to; } kText[] = {
      {"~9909PRESS _1START ~9909TO RESUME OR _3SELECT ~9909TO QUIT", "~9909PRESS _1START ~9909TO RESUME OR _3LB ~9909TO QUIT"},
      {"~9999PRESS SELECT TO CHANGE MODE", "~9999PRESS LB TO CHANGE MODE"},
      {"BACK: OPTIONS  Y: QUIT", "LB: OPTIONS  Y: QUIT"},
      // (not the "<Circle> button Back" help lines: there Back means going back, with Circle = B)
  };
  for (const auto& t : kText) {
    const size_t n = std::strlen(t.from) + 1;   // with its 0: the whole string, not a part of a longer one
    int done = 0;
    for (size_t i = 0; i + n <= size; ++i) {
      if (base[i] != BYTE(t.from[0]) || std::memcmp(base + i, t.from, n) != 0) continue;
      if (i > 0 && base[i - 1] >= 0x20 && base[i - 1] < 0x7f) continue;   // (the tail of a longer string)
      MEMORY_BASIC_INFORMATION mi;
      if (!VirtualQuery(base + i, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) continue;
      DWORD old;
      if (!VirtualProtect(base + i, n, PAGE_READWRITE, &old)) continue;
      std::memset(base + i, 0, n);
      std::memcpy(base + i, t.to, std::strlen(t.to));
      VirtualProtect(base + i, n, old, &old);
      ++done;
      i += n - 1;
    }
    Log("prompt \"%s\": %d\n", t.from, done);
  }
}

// ---- imports of the exe ----
void** FindImport(const char* dll, const char* name) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) return nullptr;
  for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
    if (_stricmp(reinterpret_cast<char*>(base + d->Name), dll) != 0) continue;
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
    auto* iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {   // ("#2": by ordinal - the game's XInputGetState)
        if (name[0] == '#' && IMAGE_ORDINAL(names->u1.Ordinal) == unsigned(std::atoi(name + 1)))
          return reinterpret_cast<void**>(&iat->u1.Function);
        continue;
      }
      auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      if (std::strcmp(reinterpret_cast<char*>(ibn->Name), name) == 0) return reinterpret_cast<void**>(&iat->u1.Function);
    }
  }
  return nullptr;
}
bool HookImport(const char* dll, const char* name, void* fn, void** orig) {
  void** slot = FindImport(dll, name);
  if (!slot) return false;
  DWORD old;
  VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
  *orig = *slot;
  *slot = fn;
  VirtualProtect(slot, sizeof(void*), old, &old);
  return true;
}

// ---- the game's XInputGetState import, pointed at GameGetState (below), not at this DLL's export: Steam's overlay
// (Steam Input on) diverts the XInputGetState of every XInput DLL in the game to its own pad - ours too - so under
// Steam the game read the raw pad: Back opened our menu AND the game's options, LB was the demo's own LB (owner,
// 2026-12-04, Steam Controller; the log: our export counted 1 call in 4658 frames, 2000 by frame 2232 without Steam).
// Our own reads (RealGetState: the system DLL) still get Steam's virtual pad. Checked every Present (KeepImport).
DWORD WINAPI GameGetState(DWORD user, XINPUT_STATE* state);
void** g_xi_slot = nullptr;
namespace arena { void MusicReport(); }
// (TXKPC_TEST_STEAM_DETOUR=1, tests: our export diverted to the raw pad, as Steam's overlay does)
DWORD WINAPI RawGetState(DWORD user, XINPUT_STATE* state) {
  if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
  bool ReadPad(XINPUT_STATE*);
  ReadPad(state);
  return ERROR_SUCCESS;
}
void TestSteamDetour(void* exported) {
  BYTE jmp[5] = {0xE9};
  const int32_t rel = int32_t(reinterpret_cast<BYTE*>(&RawGetState) - (static_cast<BYTE*>(exported) + 5));
  std::memcpy(jmp + 1, &rel, 4);
  DWORD old;
  if (VirtualProtect(exported, 5, PAGE_EXECUTE_READWRITE, &old)) {
    std::memcpy(exported, jmp, 5);
    VirtualProtect(exported, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), exported, 5);
    Log("test: our XInputGetState export diverted to the raw pad (as Steam)\n");
  }
}
void* g_detour_later = nullptr;   // (tests: the Steam-like diversion, from Present 300)
void TestSteamDetour(void* exported);
void KeepImport() {
  if (g_detour_later && g_presents >= 300) {
    TestSteamDetour(g_detour_later);
    g_detour_later = nullptr;
  }
  if (!g_xi_slot) return;
  if (*g_xi_slot == reinterpret_cast<void*>(&GameGetState)) return;
  static int told = 0;
  if (told++ < 3) Log("XInputGetState import was %p: set back to ours\n", *g_xi_slot);
  DWORD old;
  if (VirtualProtect(g_xi_slot, sizeof(void*), PAGE_READWRITE, &old)) {
    *g_xi_slot = reinterpret_cast<void*>(&GameGetState);
    VirtualProtect(g_xi_slot, sizeof(void*), old, &old);
  }
}

#include "probe.h"
#include "arena.h"
#include "probe_d3d.h"

// ---- research: the camera (TXKPC_CAMLOG=n: every n Presents). The game object is [0x59381c] (the camera code at
// 0x4339eb: camera x = (G+0x70 * P+0xa4 + G+0x719c * G+0x1838) * G+0x7198, y alike with 0x74 / 0xa8 / 0x1840 minus a
// constant, z = G+0x78 + G+0x1848; P = [G+0x944]) - the fixed-base copy only (absolute addresses).
void CamLog() {
  static const int every = std::getenv("TXKPC_CAMLOG") ? std::atoi(std::getenv("TXKPC_CAMLOG")) : 0;
  if (every <= 0 || g_presents % every) return;
  if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000) return;
  __try {
    auto* g = *reinterpret_cast<BYTE**>(0x59381c);
    if (!g) return;
    auto f = [&](BYTE* b, int o) { return *reinterpret_cast<float*>(b + o); };
    auto d = [&](BYTE* b, int o) { return *reinterpret_cast<double*>(b + o); };
    BYTE* pl = *reinterpret_cast<BYTE**>(g + 0x944);
    Log("cam %llu: f70 %.4f f74 %.4f f78 %.4f w719c %.4f s7198 %.4f c1838 %.4f c1840 %.4f c1848 %.4f | cam %.4f %.4f %.4f"
        " | P %p a4 %.4f a8 %.4f\n",
        (unsigned long long)g_presents, f(g, 0x70), f(g, 0x74), f(g, 0x78), f(g, 0x719c), f(g, 0x7198), d(g, 0x1838),
        d(g, 0x1840), d(g, 0x1848), f(g, 0x71a0), f(g, 0x71a4), f(g, 0x71a8), pl, pl ? f(pl, 0xa4) : 0.f,
        pl ? f(pl, 0xa8) : 0.f);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

// ---- the camera (2026-12-04; owner + a player: the claw left the screen on big webs - levels 5 and 9 - and "the
// camera is too tight: an FOV slider?"). Traced in both games (NOTES.md "VITA CAMERA TRACED"): the PS Vita's camera
// code and numbers are the demo's, but for one line - the demo lowers the eye by 0.2 (0x433a52: fld eye y; fsub
// [0x519c10] at 0x433a58; the look target follows it), which lifts the picture: the claw left the bottom of the screen
// on big webs. "Camera: PS Vita" (camera_follow = 1, the default; the key kept from v1.5.0) takes that fsub out (6
// NOPs, put back for "Original (VR demo)"); written at each Present, so the menu changes it at once.
// The view: in monitor mode the screen's projection is the desktop "eye" the VR code renders through: 0x47ed40
// (fastcall: view out, projection out, a flag; 45 degrees vertical, the window's aspect), called at 0x433c57 and
// 0x435964. The game's own per-pass projections (0x43bc10 at 0x433db5 ...) did NOT change the picture (tested). After
// it, HookEyeMat widens the view: (1) with the PS Vita camera, a screen narrower than 16:9 (the Deck's 16:10, 4:3)
// keeps the Vita's 16:9 width of view (the height grows); (2) the menu's "Field of view" (setting fov, degrees vertical
// at 16:9; 45 = as made) scales the view's size by tan(fov / 2) / tan(22.5 deg). The score / level texts are in the 3D
// scene (a VR game): they get smaller with it.
// v1.5.0's camera_follow = 1 raised the per-level follow fraction (record +0xa8) to 1.4 in three records while the
// claw was in the lower half; save states from then may hold it: put back (FixFollow).
constexpr float kVitaAspect = 16.f / 9.f;
float g_eye_k = 1, g_eye_aspect = 16.0f / 9;   // the FOV factor HookEyeMat applied last + the aspect (for the HUD)
float g_fov_tan_scale = 1;   // tan(fov / 2) / tan(22.5 deg) from the menu's Field of view
bool g_vita_camera = true;
using EyeMatFn = void(__fastcall*)(float* view, float* proj, int flag);
EyeMatFn g_real_eye_mat = nullptr;

// After the game's 0x47ed40 made the desktop eye's view and projection (D3D-style perspective: [0] = 1 / (tan x
// aspect), [5] = 1 / tan of the vertical half angle): widen it.
void __fastcall HookEyeMat(float* view, float* proj, int flag) {
  g_real_eye_mat(view, proj, flag);
  if (!(proj[0] > 0.01f && proj[5] > 0.01f)) return;
  const float aspect = proj[5] / proj[0];
  float k = g_fov_tan_scale;   // how much larger tan(half angle) becomes
  if (g_vita_camera && aspect < kVitaAspect - 0.001f) k *= kVitaAspect / aspect;
  static float logged_aspect = 0, logged_k = 0;
  static int logs = 0;
  if ((aspect != logged_aspect || k != logged_k) && logs < 20) {
    ++logs;
    logged_aspect = aspect;
    logged_k = k;
    Log("camera: eye projection aspect %.4f, vertical fov %.2f -> %.2f deg\n", aspect,
        2 * std::atan(1 / proj[5]) * 57.29578f, 2 * std::atan(k / proj[5]) * 57.29578f);
  }
  g_eye_k = k;
  g_eye_aspect = aspect;
  if (k == 1) return;
  proj[0] /= k;
  proj[5] /= k;
}

// ---- the HUD (owner, 2026-12-04: "quite far into the centre ... moves in with FOV changes; always eg 15% from the
// edge, even when we change FOV"). The score / lives / PURE MODE / LEVEL texts are a pass of their own (0x434a60: its
// view into the renderer's pass block +0x918, then its projection 0x43bc10 called at 0x434abb; the texts follow from
// 0x434b05, fixed positions such as "LEVEL %d" at 0x434be1). On screen it goes through the desktop eye like the rest,
// so our FOV shrinks it towards the centre. After that call its view's x and y rows are scaled by g_eye_k (the FOV
// undone: the HUD as made at 45 deg) x a spread from the centre that puts its outer edges g_hud_edge from the
// screen's edges. As made (measured, 45 deg, 16:9): left edge (the lives boxes) 17.2% in = x 0.656, top (PURE MODE)
// and bottom (LEVEL) 16% = y 0.68; x grows on screens narrower than 16:9 (x 0.656 x (16/9) / aspect). The texts grow
// by the same spread (1.07 / 1.03 for 15%).
using PassProjFn = float*(__cdecl*)(float, float, float, float);
PassProjFn g_real_pass_proj = nullptr;
constexpr float kHudX = 0.656f, kHudY = 0.68f;
float g_hud_edge = 0.10f;   // setting hud_edge (percent); 0 = where the game puts it (FOV still undone)
float* __cdecl HookHudProj(float a, float b, float c, float d) {
  float* r = g_real_pass_proj(a, b, c, d);
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* rend = *reinterpret_cast<BYTE**>(base + (0x593824 - 0x400000));
  float sx = 1, sy = 1;
  if (g_hud_edge > 0) {
    sx = (1 - 2 * g_hud_edge) / (kHudX * (16.0f / 9) / g_eye_aspect);
    sy = (1 - 2 * g_hud_edge) / kHudY;
  }
  sx *= g_eye_k;
  sy *= g_eye_k;
  if (rend && (sx != 1 || sy != 1)) {
    const int e = *reinterpret_cast<int*>(rend + 0x20e8);
    auto* view = reinterpret_cast<float*>(
        rend + (((*reinterpret_cast<int*>(rend + e * 4 + 0x20d8) + e * 8) * 3) << 6) + 0x918);
    for (int i = 0; i < 4; ++i) view[i] *= sx;       // row x
    for (int i = 4; i < 8; ++i) view[i] *= sy;       // row y
  }
  return r;
}

// ---- keep the claw in view (owner, 2026-12-04: "always keep the claw onscreen within ~5% of the edge"). Measured
// (NOTES.md "CLAW MARGIN"): the playfield is drawn through eye projection x eye view (0x47ed40's outputs, after our
// FOV) x the playfield pass's look-at (eye G+0x71a0..a8, target = eye x record +0xac / +0xb0 at z = G+0x78 + G+0x1848
// + 6, up (0, -1, 0); 0x4340fc). The web's near rim is a table of doubles (x, y, z) at G+0x960 + 24 x vertex (the
// claw's draw code 0x414500 reads it); the claw = player ([G+0x680]) +0x20, a double: vertex index + fraction, and it
// spans one lane from there. Each game frame (the call at 0x433c57, after the eye and target are made, before every
// pass) the claw's span - pushed out from the web's centre by kClawOut, the claw stands proud of the rim - is
// projected; if a point is outside the inner (1 - 2 x margin) of the screen, eye and target move together (a pure
// sideways shift of the camera) by just enough. Frames the bridge draws again between game ticks skip the game's eye
// code (0x4339e3), so the eye still holds our last shift: taken out first (g_shift).
// Measured against the drawn claw (60 shots, both cameras): it reaches 1.18 x the rim distance out from the web's
// centre and its arms 20% of a lane past each lane edge; with these it stayed inside the computed box in every one.
constexpr double kClawOut = 1.2, kClawSpread = 0.2;
struct Shift { bool on = false; float wrote_x = 0, wrote_y = 0, dx = 0, dy = 0; } g_shift;

struct Mat4 { double m[16]; };
Mat4 Mul(const Mat4& a, const Mat4& b) {
  Mat4 r{};
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += a.m[i * 4 + k] * b.m[k * 4 + j];
      r.m[i * 4 + j] = s;
    }
  return r;
}
Mat4 FromFloats(const float* f) { Mat4 r; for (int i = 0; i < 16; ++i) r.m[i] = f[i]; return r; }
// The game's look-at (0x43b9f0): rows x = up x z, y = z x x, z = (target - eye) normalised; column vectors.
Mat4 LookAt(const double e[3], const double t[3]) {
  double z[3] = {t[0] - e[0], t[1] - e[1], t[2] - e[2]};
  double l = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
  for (double& v : z) v /= l;
  const double up[3] = {0, -1, 0};
  double x[3] = {up[1] * z[2] - up[2] * z[1], up[2] * z[0] - up[0] * z[2], up[0] * z[1] - up[1] * z[0]};
  l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
  for (double& v : x) v /= l;
  const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
  Mat4 r{};
  const double* rows[3] = {x, y, z};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) r.m[i * 4 + j] = rows[i][j];
    r.m[i * 4 + 3] = -(rows[i][0] * e[0] + rows[i][1] * e[1] + rows[i][2] * e[2]);
  }
  r.m[15] = 1;
  return r;
}
// Screen position (-1 .. 1, y up) of a world point; false behind the eye.
bool Project(const Mat4& m, const double p[3], double* sx, double* sy) {
  const double w = m.m[12] * p[0] + m.m[13] * p[1] + m.m[14] * p[2] + m.m[15];
  if (w < 0.05) return false;
  *sx = (m.m[0] * p[0] + m.m[1] * p[1] + m.m[2] * p[2] + m.m[3]) / w;
  *sy = (m.m[4] * p[0] + m.m[5] * p[1] + m.m[6] * p[2] + m.m[7]) / w;
  return true;
}

double g_margin = 0.05;   // of the screen's width / height at each edge; 0 = off

// The claw's span on the web (pushed outward), up to 3 points; false outside play or when unreadable.
double g_claw_centre[3] = {0, 0, 0};   // (the web's centre, for the test log)
// In play: a level running, not paused, not the title / the game's menus (the claw margin's test, measured for it).
bool InPlayNow() {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* g = *reinterpret_cast<BYTE**>(base + (0x59381c - 0x400000));
  if (!g) return false;
  __try {
    return (*reinterpret_cast<uint32_t*>(g + 0x64) & 0xff) == 0 && !*reinterpret_cast<void**>(g + 0x70c8) &&
           *reinterpret_cast<void**>(g + 0x680) && *reinterpret_cast<void**>(g + 0x944);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

int ClawPoints(BYTE* g, double pts[3][3]) {
  __try {
    if ((*reinterpret_cast<uint32_t*>(g + 0x64) & 0xff) != 0 || *reinterpret_cast<void**>(g + 0x70c8)) return 0;
    BYTE* rec = *reinterpret_cast<BYTE**>(g + 0x944);
    BYTE* player = *reinterpret_cast<BYTE**>(g + 0x680);
    if (!rec || !player) return 0;
    const int n = *reinterpret_cast<int*>(rec);
    if (n < 3 || n > 64) return 0;
    const double pos = *reinterpret_cast<double*>(player + 0x20);
    if (!(pos > -1e6 && pos < 1e6)) return 0;
    auto vert = [&](int k) { return reinterpret_cast<double*>(g + 0x960 + 24 * (((k % n) + n) % n)); };
    double c[3] = {0, 0, 0};
    for (int k = 0; k < n; ++k)
      for (int a = 0; a < 3; ++a) c[a] += vert(k)[a] / n;
    for (int a = 0; a < 3; ++a) g_claw_centre[a] = c[a];
    const int i = int(std::floor(pos));
    const double f = pos - i;
    const double ts[3] = {0, 0.5, 1};
    for (int s = 0; s < 3; ++s) {
      const int k = i + int(std::floor(f + ts[s]));
      const double u = f + ts[s] - std::floor(f + ts[s]);
      const double* a = vert(k);
      const double* b = vert(k + 1);
      for (int j = 0; j < 3; ++j) {
        const double v = a[j] + (b[j] - a[j]) * u;
        pts[s][j] = j < 2 ? c[j] + (v - c[j]) * kClawOut : v;
      }
      if (!(std::abs(pts[s][0]) < 100 && std::abs(pts[s][1]) < 100)) return 0;
    }
    double e0[3], e2[3];   // the arms past the lane's edges
    for (int j = 0; j < 3; ++j) {
      e0[j] = pts[0][j] + (pts[0][j] - pts[2][j]) * kClawSpread;
      e2[j] = pts[2][j] + (pts[2][j] - pts[0][j]) * kClawSpread;
    }
    for (int j = 0; j < 3; ++j) { pts[0][j] = e0[j]; pts[2][j] = e2[j]; }
    return 3;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

// Softness (owner, 2026-12-04: "a marked switch in modes when we move the camera directly ... a lot softer"): the
// camera starts easing in kSoftZone (screen units) inside the line and the claw is squeezed towards the line
// (lim_in + k tanh(x / k): no kink where it starts, never past the line); and the shift itself glides (kGlide s time
// constant, by the clock), also back to nothing when the claw leaves the zone or play stops.
constexpr double kSoftZone = 0.2, kGlide = 0.35;
double g_glide[2] = {0, 0};
LARGE_INTEGER g_glide_at{};

void KeepClawInView(BYTE* frame, const float* view, const float* proj) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* g = *reinterpret_cast<BYTE**>(base + (0x59381c - 0x400000));
  if (!g) return;
  auto& ex = *reinterpret_cast<float*>(g + 0x71a0);
  auto& ey = *reinterpret_cast<float*>(g + 0x71a4);
  auto& tx = *reinterpret_cast<float*>(frame - 0xec);
  auto& ty = *reinterpret_cast<float*>(frame - 0xe8);
  // The game's own eye: our last shift taken out when the game didn't make a new one (a redrawn frame).
  float bx = ex, by = ey;
  if (g_shift.on && ex == g_shift.wrote_x && ey == g_shift.wrote_y) {
    bx -= g_shift.dx;
    by -= g_shift.dy;
  }
  g_shift.on = false;
  BYTE* rec = *reinterpret_cast<BYTE**>(g + 0x944);
  if (!rec) return;
  const float fx = *reinterpret_cast<float*>(rec + 0xac), fy = *reinterpret_cast<float*>(rec + 0xb0);
  tx = bx * fx;   // (as 0x433c0a makes it)
  ty = by * fy;
  ex = bx;
  ey = by;
  // The time since the last frame, for the glide.
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  const double dt = g_glide_at.QuadPart ? std::clamp(double(now.QuadPart - g_glide_at.QuadPart) / freq.QuadPart, 0.0, 0.1)
                                        : 0.0;
  g_glide_at = now;
  const double blend = 1 - std::exp(-dt / kGlide);
  double want[2] = {0, 0};   // the shift wanted now (0 = none)
  double pts[3][3];
  const bool in_play = g_margin > 0 && ClawPoints(g, pts) != 0;
  const double ez = *reinterpret_cast<float*>(g + 0x71a8);
  const double tz = *reinterpret_cast<float*>(g + 0x78) + *reinterpret_cast<double*>(g + 0x1848) + 6.0;
  const Mat4 eye = Mul(FromFloats(proj), FromFloats(view));
  auto span = [&](const double d[2], double lo[2], double hi[2]) {
    const double e3[3] = {bx + d[0], by + d[1], ez}, t3[3] = {bx * fx + d[0], by * fy + d[1], tz};
    const Mat4 m = Mul(eye, LookAt(e3, t3));
    lo[0] = lo[1] = 1e9;
    hi[0] = hi[1] = -1e9;
    for (auto& p : pts) {
      double sc[2];
      if (!Project(m, p, &sc[0], &sc[1])) return false;
      for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], sc[k]); hi[k] = std::max(hi[k], sc[k]); }
    }
    return true;
  };
  const double lim = 1 - 2 * g_margin;
  const double zone = std::min(kSoftZone, lim * 0.5), lim_in = lim - zone;
  double lo0[2], hi0[2];
  const double none[2] = {0, 0};
  if (in_play && span(none, lo0, hi0)) {
    // Where each edge of the claw's span should be: squeezed softly towards the line once inside the zone.
    auto squeeze = [&](double v) { return v <= lim_in ? v : lim_in + zone * std::tanh((v - lim_in) / zone); };
    double goal[2];
    bool act[2] = {false, false};
    for (int k = 0; k < 2; ++k) {
      if (hi0[k] - lo0[k] > 2 * lim) { goal[k] = 0; act[k] = true; continue; }   // (wider than the screen: centred)
      if (hi0[k] > lim_in) { goal[k] = squeeze(hi0[k]) - hi0[k]; act[k] = true; }
      else if (lo0[k] < -lim_in) { goal[k] = -squeeze(-lo0[k]) - lo0[k]; act[k] = true; }
    }
    // The shift that moves the span by goal on screen (Newton steps: the rate is measured each time).
    double d[2] = {0, 0};
    for (int iter = 0; iter < 4 && (act[0] || act[1]); ++iter) {
      double lo[2], hi[2];
      if (!span(d, lo, hi)) break;
      for (int k = 0; k < 2; ++k) {
        if (!act[k]) continue;
        const double moved = hi0[k] - lo0[k] > 2 * lim ? (hi[k] + lo[k]) / 2 - goal[k]
                                                       : (hi0[k] > lim_in ? hi[k] - hi0[k] : lo[k] - lo0[k]);
        const double target = hi0[k] - lo0[k] > 2 * lim ? -(hi0[k] + lo0[k]) / 2 : goal[k];
        const double miss = hi0[k] - lo0[k] > 2 * lim ? -((hi[k] + lo[k]) / 2) : target - moved;
        if (std::abs(miss) < 1e-4) continue;
        const double eps = 0.01;
        double d2[2] = {d[0], d[1]};
        d2[k] += eps;
        double lo2[2], hi2[2];
        if (!span(d2, lo2, hi2)) break;
        const double rate = ((hi2[k] + lo2[k]) - (hi[k] + lo[k])) / 2 / eps;
        if (std::abs(rate) < 1e-3) break;
        d[k] += miss / rate;
      }
    }
    want[0] = std::clamp(d[0], -3.0, 3.0);
    want[1] = std::clamp(d[1], -3.0, 3.0);
  }
  for (int k = 0; k < 2; ++k) g_glide[k] += (want[k] - g_glide[k]) * blend;
  if (std::abs(g_glide[0]) < 1e-5 && std::abs(g_glide[1]) < 1e-5) { g_glide[0] = g_glide[1] = 0; return; }
  const double d[2] = {g_glide[0], g_glide[1]};
  // (tests: TXKPC_CLAWLOG=N logs the span on screen each Nth Present)
  static const int trace = std::getenv("TXKPC_CLAWLOG") ? std::max(1, std::atoi(std::getenv("TXKPC_CLAWLOG"))) : 0;
  if (trace && in_play && g_presents % trace == uint64_t(trace - 1)) {
    double lo[2], hi[2];
    if (span(d, lo, hi))
      Log("claw %llu: x %.3f .. %.3f  y %.3f .. %.3f  shift %.3f %.3f  wanted %.3f %.3f\n",
          (unsigned long long)g_presents + 1, lo[0], hi[0], lo[1], hi[1], d[0], d[1], want[0], want[1]);
  }
  ex = float(bx + d[0]);
  ey = float(by + d[1]);
  tx = float(bx * fx + d[0]);
  ty = float(by * fy + d[1]);
  g_shift = {true, ex, ey, float(d[0]), float(d[1])};
}

// The game's frame (0x433c57): the eye (G+0x71a0 / 0x71a4) and the look target (the caller's ebp-0xec / -0xe8; ebp
// = view + 0x1bc) are made by now; every pass after uses them.
void __fastcall HookEyeMatPlay(float* view, float* proj, int flag) {
  HookEyeMat(view, proj, flag);
  KeepClawInView(reinterpret_cast<BYTE*>(view) + 0x1bc, view, proj);
}

// A rel32 call at `at` (exe address) to `target`, pointed at `to`.
bool RedirectCall(uintptr_t at, uintptr_t target, void* to) {
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* call = base + (at - 0x400000);
  BYTE* want = base + (target - 0x400000);
  __try {
    if (call[0] != 0xe8 || call + 5 + *reinterpret_cast<int32_t*>(call + 1) != want) return false;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
  DWORD old;
  if (!VirtualProtect(call + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
  *reinterpret_cast<int32_t*>(call + 1) = int32_t(reinterpret_cast<BYTE*>(to) - (call + 5));
  VirtualProtect(call + 1, 4, old, &old);
  FlushInstructionCache(GetCurrentProcess(), call, 5);
  return true;
}

void ReadCameraSettings() {
  g_vita_camera = settings::Num("camera_follow", 1) != 0;
  const double fov = std::clamp(settings::Num("fov", 40), kFovMin, kFovMax);
  g_fov_tan_scale = float(std::tan(fov * 3.14159265358979 / 360) / std::tan(22.5 * 3.14159265358979 / 180));
  g_hud_edge = float(std::clamp(settings::Num("hud_edge", 10), 0.0, 30.0) / 100);
  g_margin = std::clamp(settings::Num("claw_margin", 5), 0.0, 20.0) / 100;
}

void InstallCamera() {
  ReadCameraSettings();
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  g_real_eye_mat = reinterpret_cast<EyeMatFn>(base + (0x47ed40 - 0x400000));
  int n = 0;
  n += RedirectCall(0x433c57, 0x47ed40, reinterpret_cast<void*>(&HookEyeMatPlay));
  n += RedirectCall(0x435964, 0x47ed40, reinterpret_cast<void*>(&HookEyeMat));
  g_real_pass_proj = reinterpret_cast<PassProjFn>(base + (0x43bc10 - 0x400000));
  if (!RedirectCall(0x434abb, 0x43bc10, reinterpret_cast<void*>(&HookHudProj))) Log("camera: HUD hook FAILED\n");
  Log("camera: %d of 2 eye matrix calls hooked\n", n);
}

void FixFollow(BYTE* base) {
  struct Rec { uintptr_t at; float y; };
  static const Rec kRecs[] = {{0x52d600, 0.8f}, {0x52d6f8, 0.8f}, {0x52d7f0, 1.1f}};
  for (const Rec& r : kRecs) {
    auto* v = reinterpret_cast<float*>(base + (r.at - 0x400000) + 0xa8);
    if (*v != 1.4f) continue;
    DWORD old;
    if (VirtualProtect(v, 4, PAGE_READWRITE, &old)) {
      *v = r.y;
      VirtualProtect(v, 4, old, &old);
    }
  }
}

// Each Present: the menu's choices, the eye offset in or out.
void ApplyCamera() {
  static const BYTE kFsub[6] = {0xdc, 0x25, 0x10, 0x9c, 0x51, 0x00};   // fsub qword ptr [0x519c10]
  static const BYTE kNops[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  ReadCameraSettings();
  FixFollow(base);
  BYTE* at = base + (0x433a58 - 0x400000);
  const BYTE* want = g_vita_camera ? kNops : kFsub;
  if (std::memcmp(at, want, 6) == 0) return;
  if (std::memcmp(at, g_vita_camera ? kFsub : kNops, 6) != 0) {   // not the demo's code: leave it
    static bool told = false;
    if (!told) Log("camera: unexpected bytes at 00433a58: left alone\n");
    told = true;
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, want, 6);
  VirtualProtect(at, 6, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 6);
  Log("camera: %s\n", g_vita_camera ? "PS Vita (eye offset out)" : "original (VR demo)");
}

// ---- the level select: only levels reached ----
// Each level keeps a "restart best" in the save: start bonus (game +0x73a0) and lives - 1 (+0x7530; -1 = not
// reached); a game started on a level begins with that many (0x4314cc). The level select's limit (+0x738c, the
// selection clamped to it at 0x436d4f) is worked out at 0x4385f0 from the levels reached - then the VR demo overwrites
// it with 17 (0x438621), so unreached levels could be picked: "START BONUS 0 - BEGIN WITH 0 LIVES" and a game with -1
// lives (no lives shown, 1-ups seemingly lost; a player's report, 2026-12-05). That store becomes "limit - 1": the
// loop stops ON the first level not reached (measured: a save with levels 1-3 offered level 4, "0 lives"), so the
// furthest level reached is the last one offered (none reached past level 1: level 1 only).
void PatchLevelSelect() {
  static const BYTE kDemo[10] = {0xc7, 0x86, 0x8c, 0x73, 0x00, 0x00, 0x11, 0x00, 0x00, 0x00};   // mov [esi+738c], 11h
  static const BYTE kFix[10] = {0xff, 0x8e, 0x8c, 0x73, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90};    // dec [esi+738c]
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  BYTE* at = base + (0x438621 - 0x400000);
  if (std::memcmp(at, kFix, 10) == 0) return;
  if (std::memcmp(at, kDemo, 10) != 0) {   // not the demo's code: leave it
    static bool told = false;
    if (!told) Log("level select: unexpected bytes at 00438621: left alone\n");
    told = true;
    return;
  }
  DWORD old;
  if (!VirtualProtect(at, 10, PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(at, kFix, 10);
  VirtualProtect(at, 10, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, 10);
  Log("level select: only levels reached (the demo's 17 taken out, limit - 1)\n");
}

// ---- the player's name on the high-score boards ----
// The demo has no name entry: like the PS Vita game (NOTES.md "TxK player name on the high scores") a new score row
// takes the name in its score object - the object at [0x593784] (made at 0x404730), name at +0x28 (20 bytes), set to
// "last-logged" at start-up (0x409a93) and never changed - copied by the insert at 0x409640 (called at 0x409d42).
// The loaded save (debug_savedata.dat, as in the file) is at [0x593830] + 0x89c: "TXKDATA", then three boards of
// 0x134 at + 0x8a4: "SCOREL0", the name (20), 10 rows of 0x1c {score, rank, name (20)}; the byte at + 0x1130 is 1
// while it is being read / written (0x409e6a waits on it). The score object's copy shown on the boards: names at +0x8c,
// 10 x 0x11 (0x409920). Each Present, with a name set (player_name): the name written into the score object (new
// scores take it at once), and rows named "last-logged" or the previous name (high_score_name) renamed - in memory;
// the game writes them to the save with its next score.
std::string g_names_applied;   // (the name last written; logged once per change)
void ApplyPlayerName() {
  const std::string name = settings::Str("player_name", "").substr(0, 16);
  if (name.empty()) return;
  auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  if (std::memcmp(base + (0x50cbe8 - 0x400000), "last-logged", 12) != 0) {   // not the demo's exe: leave it
    static bool told = false;
    if (!told) Log("player name: not the demo's exe, left alone\n");
    told = true;
    return;
  }
  const std::string old_name = settings::Str("high_score_name", "");
  auto put = [&](char* at, size_t size) {
    char b[20] = {};
    std::memcpy(b, name.data(), std::min(name.size(), size - 1));
    if (std::memcmp(at, b, size) != 0) std::memcpy(at, b, size);
  };
  auto is_old = [&](const char* at, size_t size) {
    const std::string s(at, strnlen(at, size));
    return s != name && (s == "last-logged" || (!old_name.empty() && s == old_name));
  };
  int renamed = 0;
  bool boards = false;   // (the save was there: high_score_name may move on)
  if (BYTE* obj = *reinterpret_cast<BYTE**>(base + (0x593784 - 0x400000))) {
    put(reinterpret_cast<char*>(obj + 0x28), 20);
    for (int r = 0; r < 10; ++r) {
      char* n = reinterpret_cast<char*>(obj + 0x8c + r * 0x11);
      if (is_old(n, 0x11)) { put(n, 0x11); ++renamed; }
    }
  }
  if (BYTE* save = *reinterpret_cast<BYTE**>(base + (0x593830 - 0x400000)); save && save[0x1130] != 1) {
    for (int b = 0; b < 3; ++b) {
      BYTE* board = save + 0x8a4 + b * 0x134;
      if (std::memcmp(board, "SCOREL0", 8) != 0) continue;
      boards = true;
      if (is_old(reinterpret_cast<char*>(board + 8), 20)) put(reinterpret_cast<char*>(board + 8), 20);
      for (int r = 0; r < 10; ++r) {
        char* n = reinterpret_cast<char*>(board + 0x1c + r * 0x1c + 8);
        if (is_old(n, 20)) { put(n, 20); ++renamed; }
      }
    }
  }
  if (renamed) Log("player name: %d rows renamed to \"%s\"\n", renamed, name.c_str());
  if (boards && name != g_names_applied) {
    Log("player name: \"%s\" (boards had \"%s\")\n", name.c_str(), old_name.c_str());
    g_names_applied = name;
    if (name != old_name) settings::Save("high_score_name", name);
  }
}

// ---- tests: another desktop size ----
int g_test_w = 0, g_test_h = 0;
using DesktopRectFn = BOOL(WINAPI*)(HWND, RECT*);
DesktopRectFn g_real_desktop_rect = nullptr;
BOOL WINAPI HookDesktopRect(HWND desktop, RECT* r) {
  const BOOL ok = g_real_desktop_rect(desktop, r);
  if (ok && r) *r = {0, 0, g_test_w, g_test_h};
  return ok;
}

// ---- sound: FMOD's master volume ----
void* g_fmod_system = nullptr;
using SysCreateFn = int(WINAPI*)(void**);
SysCreateFn g_real_sys_create = nullptr;
int WINAPI HookSysCreate(void** sys) {
  const int r = g_real_sys_create(sys);
  if (r == 0 && sys) { g_fmod_system = *sys; arena::Record(200, *sys); }
  Log("FMOD_System_Create: %d\n", r);
  // TXKPC_WAV=1 (tests: its loudness for volume.cpp): FMOD's own WAV writer instead of the sound card, in real time
  // (FMOD_OUTPUTTYPE_WAVWRITER = 3 in this FMOD); it writes fmodoutput.wav in the game's folder.
  if (r == 0 && std::getenv("TXKPC_WAV")) {
    auto set_output = reinterpret_cast<int(WINAPI*)(void*, int)>(
        GetProcAddress(GetModuleHandleW(L"fmod.dll"), "FMOD_System_SetOutput"));
    Log("FMOD output: WAV writer: %d\n", set_output ? set_output(*sys, 3) : -1);
  }
  return r;
}
float g_applied_gain = -1.f;
void ApplyGain() {
  if (!g_fmod_system) return;
  const float gain = volume::Gain();
  if (gain == g_applied_gain) return;
  HMODULE fmod = GetModuleHandleW(L"fmod.dll");
  auto get_master = reinterpret_cast<int(WINAPI*)(void*, void**)>(GetProcAddress(fmod, "FMOD_System_GetMasterChannelGroup"));
  auto set_volume = reinterpret_cast<int(WINAPI*)(void*, float)>(GetProcAddress(fmod, "FMOD_ChannelGroup_SetVolume"));
  void* group = nullptr;
  if (get_master && set_volume && get_master(g_fmod_system, &group) == 0 && group) {
    const int r = set_volume(group, gain);
    Log("master volume %.3f: %d\n", gain, r);
    g_applied_gain = gain;
  }
}

// ---- the menu over the game: D3D11 ----
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_real_present = nullptr;

struct Overlay {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext1* ctx = nullptr;
  ID3DDeviceContextState* state = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11SamplerState* sampler = nullptr;
  ID3D11BlendState* blend = nullptr;
  ID3D11Texture2D* frozen = nullptr;   // the game's last picture
  ID3D11ShaderResourceView* frozen_srv = nullptr;
  ID3D11Texture2D* menu_tex = nullptr; // the menu, drawn by SDL into `surface`
  ID3D11ShaderResourceView* menu_srv = nullptr;
  int bw = 0, bh = 0, mw = 0, mh = 0;
  SDL_Surface* surface = nullptr;
  SDL_Renderer* ren = nullptr;
  bool ok = false;
} g_ov;

template <class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

void FreeSized() {
  Release(g_ov.frozen_srv);
  Release(g_ov.frozen);
  Release(g_ov.menu_srv);
  Release(g_ov.menu_tex);
  if (g_ov.ren) SDL_DestroyRenderer(g_ov.ren);
  if (g_ov.surface) SDL_DestroySurface(g_ov.surface);
  g_ov.ren = nullptr;
  g_ov.surface = nullptr;
  g_ov.bw = g_ov.bh = 0;
}

// Ready for this swap chain's back buffer; false: can't draw (logged).
bool PrepareOverlay(IDXGISwapChain* sc, ID3D11Texture2D* bb) {
  D3D11_TEXTURE2D_DESC bd;
  bb->GetDesc(&bd);
  if (!g_ov.ctx) {   // (not g_ov.dev: a test screenshot before the first menu sets that one alone)
    if (const HRESULT hr = g_ov.dev ? S_OK : sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_ov.dev));
        FAILED(hr)) {
      Log("overlay: GetDevice %08lx\n", hr);
      return false;
    }
    ID3D11DeviceContext* c = nullptr;
    g_ov.dev->GetImmediateContext(&c);
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_ov.ctx));
    c->Release();
    ID3D11Device1* d1 = nullptr;
    g_ov.dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1));
    if (!g_ov.ctx || !d1) { Log("overlay: no D3D11.1\n"); Release(d1); return false; }
    const D3D_FEATURE_LEVEL fl = g_ov.dev->GetFeatureLevel();
    const UINT flags = (g_ov.dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                           ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    HRESULT hr = d1->CreateDeviceContextState(flags, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                              &g_ov.state);
    d1->Release();
    if (FAILED(hr)) { Log("overlay: context state %08lx\n", hr); return false; }
    g_ov.dev->CreateVertexShader(kOverlayVS, sizeof(kOverlayVS), nullptr, &g_ov.vs);
    g_ov.dev->CreatePixelShader(kOverlayPS, sizeof(kOverlayPS), nullptr, &g_ov.ps);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_ov.dev->CreateSamplerState(&sd, &g_ov.sampler);
    D3D11_BLEND_DESC bl{};
    bl.RenderTarget[0].BlendEnable = TRUE;   // premultiplied (see Draw: SDL's blending into a clear surface)
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_ov.dev->CreateBlendState(&bl, &g_ov.blend);
    g_ov.ok = g_ov.vs && g_ov.ps && g_ov.sampler && g_ov.blend;
    Log("overlay: device ready (%s), back buffer %ux%u format %d samples %u\n", g_ov.ok ? "ok" : "FAILED", bd.Width,
        bd.Height, int(bd.Format), bd.SampleDesc.Count);
  }
  if (!g_ov.ok) return false;
  if (int(bd.Width) != g_ov.bw || int(bd.Height) != g_ov.bh) {
    FreeSized();
    D3D11_TEXTURE2D_DESC fd = bd;
    fd.SampleDesc = {1, 0};
    fd.Usage = D3D11_USAGE_DEFAULT;
    fd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    fd.CPUAccessFlags = 0;
    fd.MiscFlags = 0;
    fd.MipLevels = fd.ArraySize = 1;
    if (FAILED(g_ov.dev->CreateTexture2D(&fd, nullptr, &g_ov.frozen)) ||
        FAILED(g_ov.dev->CreateShaderResourceView(g_ov.frozen, nullptr, &g_ov.frozen_srv))) {
      Log("overlay: frozen texture failed\n");
      return false;
    }
    // The menu at about 1080 lines (4K: half size, scaled up smoothly): the software renderer's work stays small.
    const int k = std::max(1, int(std::lround(bd.Height / 1080.0)));
    g_ov.mw = int(bd.Width) / k;
    g_ov.mh = int(bd.Height) / k;
    D3D11_TEXTURE2D_DESC md{};
    md.Width = UINT(g_ov.mw);
    md.Height = UINT(g_ov.mh);
    md.MipLevels = md.ArraySize = 1;
    md.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    md.SampleDesc = {1, 0};
    md.Usage = D3D11_USAGE_DYNAMIC;
    md.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    md.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_ov.dev->CreateTexture2D(&md, nullptr, &g_ov.menu_tex)) ||
        FAILED(g_ov.dev->CreateShaderResourceView(g_ov.menu_tex, nullptr, &g_ov.menu_srv))) {
      Log("overlay: menu texture failed\n");
      return false;
    }
    g_ov.surface = SDL_CreateSurface(g_ov.mw, g_ov.mh, SDL_PIXELFORMAT_RGBA32);
    g_ov.ren = g_ov.surface ? SDL_CreateSoftwareRenderer(g_ov.surface) : nullptr;
    if (!g_ov.ren) {
      Log("overlay: software renderer: %s\n", SDL_GetError());
      return false;
    }
    g_ov.bw = int(bd.Width);
    g_ov.bh = int(bd.Height);
    Log("overlay: %dx%d, menu drawn at %dx%d\n", g_ov.bw, g_ov.bh, g_ov.mw, g_ov.mh);
  }
  return true;
}

void Freeze(ID3D11Texture2D* bb) {
  D3D11_TEXTURE2D_DESC bd;
  bb->GetDesc(&bd);
  if (bd.SampleDesc.Count > 1) g_ov.ctx->ResolveSubresource(g_ov.frozen, 0, bb, 0, bd.Format);
  else g_ov.ctx->CopyResource(g_ov.frozen, bb);
}

// The frozen picture and the menu over it, into the back buffer.
void DrawOverlay(ID3D11Texture2D* bb) {
  // The menu, by SDL's software renderer into a clear surface. Its blending (rgb = src * a + dst * (1 - a),
  // a = a + dst_a * (1 - a)) leaves premultiplied colour, and ADD blending adds colour without coverage: drawn over the
  // game with ONE, INV_SRC_ALPHA both come out as they would on the screen.
  SDL_SetRenderDrawBlendMode(g_ov.ren, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(g_ov.ren, 0, 0, 0, 0);
  SDL_RenderClear(g_ov.ren);
  menu::Draw(g_ov.ren, g_ov.mw, g_ov.mh);
  menu::DrawToast(g_ov.ren, g_ov.mw, g_ov.mh, SDL_GetTicksNS());
  SDL_RenderPresent(g_ov.ren);
  D3D11_MAPPED_SUBRESOURCE m;
  if (SUCCEEDED(g_ov.ctx->Map(g_ov.menu_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
    for (int y = 0; y < g_ov.mh; ++y)
      std::memcpy(static_cast<BYTE*>(m.pData) + size_t(y) * m.RowPitch,
                  static_cast<BYTE*>(g_ov.surface->pixels) + size_t(y) * g_ov.surface->pitch, size_t(g_ov.mw) * 4);
    g_ov.ctx->Unmap(g_ov.menu_tex, 0);
  }
  ID3D11RenderTargetView* rtv = nullptr;
  D3D11_TEXTURE2D_DESC bd;
  bb->GetDesc(&bd);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rd.Format = bd.Format;
  rd.ViewDimension = bd.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
  if (FAILED(g_ov.dev->CreateRenderTargetView(bb, &rd, &rtv))) return;
  ID3DDeviceContextState* prev = nullptr;
  g_ov.ctx->SwapDeviceContextState(g_ov.state, &prev);
  D3D11_VIEWPORT vp{0, 0, float(bd.Width), float(bd.Height), 0, 1};
  g_ov.ctx->RSSetViewports(1, &vp);
  g_ov.ctx->OMSetRenderTargets(1, &rtv, nullptr);
  g_ov.ctx->IASetInputLayout(nullptr);
  g_ov.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g_ov.ctx->VSSetShader(g_ov.vs, nullptr, 0);
  g_ov.ctx->PSSetShader(g_ov.ps, nullptr, 0);
  g_ov.ctx->PSSetSamplers(0, 1, &g_ov.sampler);
  g_ov.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
  g_ov.ctx->PSSetShaderResources(0, 1, &g_ov.frozen_srv);
  g_ov.ctx->Draw(3, 0);
  g_ov.ctx->OMSetBlendState(g_ov.blend, nullptr, 0xffffffff);
  g_ov.ctx->PSSetShaderResources(0, 1, &g_ov.menu_srv);
  g_ov.ctx->Draw(3, 0);
  ID3D11ShaderResourceView* none = nullptr;
  g_ov.ctx->PSSetShaderResources(0, 1, &none);
  g_ov.ctx->SwapDeviceContextState(prev, nullptr);
  Release(prev);
  rtv->Release();
}

// TXKPC_SHOT: the back buffer as a 24-bit BMP.
void SaveShot(ID3D11Texture2D* bb, const std::string& file) {
  if (!g_ov.dev) return;
  D3D11_TEXTURE2D_DESC d;
  bb->GetDesc(&d);
  D3D11_TEXTURE2D_DESC sd = d;
  sd.SampleDesc = {1, 0};
  sd.Usage = D3D11_USAGE_STAGING;
  sd.BindFlags = 0;
  sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  sd.MiscFlags = 0;
  ID3D11Texture2D* st = nullptr;
  if (const HRESULT hr = g_ov.dev->CreateTexture2D(&sd, nullptr, &st); FAILED(hr)) {
    Log("shot %s: staging texture %08lx; %s\n", file.c_str(), hr, AddressSpace().c_str());
    return;
  }
  ID3D11DeviceContext* c = nullptr;
  g_ov.dev->GetImmediateContext(&c);
  if (d.SampleDesc.Count > 1) {
    Freeze(bb);
    c->CopyResource(st, g_ov.frozen);
  } else {
    c->CopyResource(st, bb);
  }
  D3D11_MAPPED_SUBRESOURCE m;
  if (SUCCEEDED(c->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
    const bool bgr = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const int w = int(d.Width), h = int(d.Height), row = (w * 3 + 3) & ~3;
    std::vector<BYTE> out(size_t(row) * h);
    for (int y = 0; y < h; ++y) {
      const BYTE* s = static_cast<BYTE*>(m.pData) + size_t(y) * m.RowPitch;
      BYTE* o = out.data() + size_t(h - 1 - y) * row;
      for (int x = 0; x < w; ++x) {
        o[x * 3 + 0] = bgr ? s[x * 4 + 0] : s[x * 4 + 2];
        o[x * 3 + 1] = s[x * 4 + 1];
        o[x * 3 + 2] = bgr ? s[x * 4 + 2] : s[x * 4 + 0];
      }
    }
    c->Unmap(st, 0);
    if (FILE* f = std::fopen(file.c_str(), "wb")) {
      BITMAPFILEHEADER fh{};
      BITMAPINFOHEADER ih{};
      fh.bfType = 0x4d42;
      fh.bfOffBits = sizeof(fh) + sizeof(ih);
      fh.bfSize = DWORD(fh.bfOffBits + out.size());
      ih.biSize = sizeof(ih);
      ih.biWidth = w;
      ih.biHeight = h;
      ih.biPlanes = 1;
      ih.biBitCount = 24;
      std::fwrite(&fh, sizeof(fh), 1, f);
      std::fwrite(&ih, sizeof(ih), 1, f);
      std::fwrite(out.data(), 1, out.size(), f);
      std::fclose(f);
      Log("shot %llu: %s (%dx%d format %d)\n", (unsigned long long)g_presents, file.c_str(), w, h, int(d.Format));
    }
  }
  c->Release();
  st->Release();
}

void ShotsFor(IDXGISwapChain* sc) {
  for (const TestShot& s : g_shots)
    if (s.at == g_presents) {
      ID3D11Texture2D* bb = nullptr;
      if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb)))) {
        if (!g_ov.dev) sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_ov.dev));
        SaveShot(bb, s.file);
        bb->Release();
      }
    }
}

bool KeyDown(HWND hwnd, int vk) { return GetForegroundWindow() == hwnd && (GetAsyncKeyState(vk) & 0x8000); }

// The menu, until it has closed: the game waits in its Present meanwhile. Each frame: its window's messages, the pad
// (and the arrow keys / Enter / Esc while its window has the front), the menu, the frozen picture + the menu presented.
void RunMenu(IDXGISwapChain* sc, UINT sync, ID3D11Texture2D* bb_first) {
  DXGI_SWAP_CHAIN_DESC scd{};
  sc->GetDesc(&scd);
  const HWND hwnd = scd.OutputWindow;
  Freeze(bb_first);
  menu::Open();
  Log("menu open (present %llu)\n", (unsigned long long)g_presents);
  uint32_t prev_held = 0xffffffffu;   // (buttons held at the start are not new presses)
  bool quit = false;
  const uint64_t t0 = SDL_GetTicksNS();
  while (menu::Shown()) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        PostQuitMessage(int(msg.wParam));
        quit = true;
        break;
      }
      // Typing in a text entry (the player name): characters, Backspace / Home / End, kept from the game.
      if (msg.message == WM_CHAR && msg.wParam >= 32 && msg.wParam < 127) {
        char text[2] = {char(msg.wParam), 0};
        SDL_Event e{};
        e.type = SDL_EVENT_TEXT_INPUT;
        e.text.text = text;
        if (menu::HandleEvent(e)) continue;
      }
      if (msg.message == WM_KEYDOWN && (msg.wParam == VK_BACK || msg.wParam == VK_HOME || msg.wParam == VK_END)) {
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.scancode = msg.wParam == VK_BACK ? SDL_SCANCODE_BACKSPACE
                         : msg.wParam == VK_HOME ? SDL_SCANCODE_HOME : SDL_SCANCODE_END;
        if (menu::HandleEvent(e)) continue;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (quit) break;
    XINPUT_STATE st;
    ReadPad(&st);
    const XINPUT_GAMEPAD& g = st.Gamepad;
    const WORD w = g.wButtons;
    menu::Nav nav;
    nav.up = (w & XINPUT_GAMEPAD_DPAD_UP) || g.sThumbLY > 20000 || KeyDown(hwnd, VK_UP);
    nav.down = (w & XINPUT_GAMEPAD_DPAD_DOWN) || g.sThumbLY < -20000 || KeyDown(hwnd, VK_DOWN);
    nav.left = (w & XINPUT_GAMEPAD_DPAD_LEFT) || g.sThumbLX < -20000 || KeyDown(hwnd, VK_LEFT);
    nav.right = (w & XINPUT_GAMEPAD_DPAD_RIGHT) || g.sThumbLX > 20000 || KeyDown(hwnd, VK_RIGHT);
    nav.ok = (w & XINPUT_GAMEPAD_A) || KeyDown(hwnd, VK_RETURN);
    nav.back = (w & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) || KeyDown(hwnd, VK_ESCAPE);
    nav.cancel = (w & XINPUT_GAMEPAD_BACK) || KeyDown(hwnd, VK_ESCAPE);
    nav.reset = (w & XINPUT_GAMEPAD_Y) || KeyDown(hwnd, VK_DELETE);
    const uint32_t held = HeldBits(g);
    if (prev_held == 0xffffffffu) prev_held = held;
    const uint32_t pressed = held & ~prev_held;
    prev_held = held;
    for (int b = 0; b < controls::kButtonCount; ++b)
      if (pressed >> b & 1) { nav.new_button = b; break; }
    const int action = menu::Update(nav, SDL_GetTicksNS());
    if (action == menu::kQuit) {
      Log("menu: return to launcher\n");
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    if (action == menu::kSaveState || action == menu::kLoadState) {
      const fs::path slot = SlotPath();
      const std::string file = slot.string();
      const std::string n = std::to_string(std::clamp(int(settings::Num("state_slot", 1)), 1, 5));
      std::error_code ec;
      if (action == menu::kSaveState) {
        fs::create_directories(slot.parent_path(), ec);
        const bool ok = arena::SaveFile(file.c_str());
        Log("save state: %s\n", ok ? "ok" : "FAILED");
        menu::Toast(ok ? "State saved in slot " + n : arena::g_why, SDL_GetTicksNS());
      } else {
        const bool ok = arena::LoadFile(file.c_str());
        Log("load state: %s\n", ok ? "ok" : "FAILED");
        if (ok) menu::Close();   // (back to the game at once)
        else menu::Toast(arena::g_why, SDL_GetTicksNS());
      }
    }
    if (action == kPlayerNameAction)   // (ApplyPlayerName gives it to the game at the next Present)
      menu::Toast("Name saved: your scores use it now", SDL_GetTicksNS());
    if (action != menu::kNone) Log("menu action %d\n", action);
    settings::Reload();
    ApplyGain();
    ID3D11Texture2D* bb = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb)))) break;
    DrawOverlay(bb);
    bb->Release();
    ++g_presents;
    ShotsFor(sc);
    if (FAILED(g_real_present(sc, sync ? sync : 1, 0))) break;
    if (SDL_GetTicksNS() - t0 > 3600ull * 1000000000ull) break;   // (an hour: something is wrong)
  }
  if (menu::IsOpen()) menu::Close();
  // Buttons still held (B / Back / A that closed it) stay away from the game until let go.
  XINPUT_STATE st;
  ReadPad(&st);
  g_latch = HeldBits(st.Gamepad);
  g_prev_buttons = st.Gamepad.wButtons;
  Log("menu closed after %.1f s\n", (SDL_GetTicksNS() - t0) / 1e9);
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
  static bool first = true;
  if (first) {
    first = false;
    Log("Present hooked: first call\n");
    arena::TakeBaseline();
    g_sdl_start = true;   // (other pads: from here on, see ReadSdlPad)
    XINPUT_GAMEPAD unused;
    ReadSdlPad(&unused);
    arena::Record(102, sc);
    ID3D11Texture2D* back = nullptr;   // kind 103: the swap chain's back buffer (an RTV may view it)
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) {
      arena::Record(103, back);
      back->Release();
    }
  }
  ApplyGain();
  if (!(flags & DXGI_PRESENT_TEST)) {   // Back: the menu
    XINPUT_STATE pad;
    if (ReadPad(&pad)) {
      const WORD w = pad.Gamepad.wButtons;
      if ((w & XINPUT_GAMEPAD_BACK) && !(g_prev_buttons & XINPUT_GAMEPAD_BACK)) {
        g_menu_request = true;
        Log("Back at present %llu\n", (unsigned long long)g_presents);
      }
      g_prev_buttons = w;
    }
  }
  if (g_menu_request && !(flags & DXGI_PRESENT_TEST)) {
    g_menu_request = false;
    ID3D11Texture2D* bb = nullptr;
    const HRESULT hr = sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
    if (SUCCEEDED(hr)) {
      if (PrepareOverlay(sc, bb)) {
        RunMenu(sc, sync, bb);
        bb->Release();
        return S_OK;   // (the game's frame was shown under the menu)
      }
      Log("menu: the overlay could not be prepared\n");
      bb->Release();
    } else {
      Log("menu: GetBuffer %08lx\n", hr);
    }
  }
  if (!(flags & DXGI_PRESENT_TEST)) {
    ++g_presents;
    ShotsFor(sc);
    // TXKPC_TEST_LOAD=<present> (tests): load the menu's save slot then, as its Load state does.
    static const uint64_t test_load = std::getenv("TXKPC_TEST_LOAD") ? std::strtoull(std::getenv("TXKPC_TEST_LOAD"), nullptr, 10) : 0;
    if (test_load && g_presents == test_load)
      Log("test load state: %s\n", arena::LoadFile(SlotPath().string().c_str()) ? "ok" : arena::g_why.c_str());
    ApplyCamera();
    PatchLevelSelect();
    ApplyPlayerName();
    KeepImport();
    arena::MusicReport();
    CamLog();
    probe::Tick(sc, g_presents);
    arena::DumpTick(g_presents);
    probe_d3d::Tick(g_presents);
  }
  return g_real_present(sc, sync, flags);
}

// The swap chains' Present (shared by all of them: one vtable in dxgi.dll), through a throwaway one.
bool g_hook_tried = false;
void HookPresentOnce() {
  if (g_hook_tried) return;
  g_hook_tried = true;
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
  wc.lpszClassName = L"txkpc_probe";
  RegisterClassW(&wc);
  HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
  DXGI_SWAP_CHAIN_DESC d{};
  d.BufferDesc.Width = d.BufferDesc.Height = 16;
  d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  d.BufferCount = 1;
  d.OutputWindow = w;
  d.Windowed = TRUE;
  d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  IDXGISwapChain* sc = nullptr;
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  HMODULE d3d = LoadLibraryW(L"d3d11.dll");
  auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain"));
  HRESULT hr = create ? create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc,
                               &dev, nullptr, &ctx)
                      : E_FAIL;
  if (SUCCEEDED(hr)) {
    void** vt = *reinterpret_cast<void***>(sc);
    DWORD old;
    VirtualProtect(&vt[8], sizeof(void*), PAGE_READWRITE, &old);
    g_real_present = reinterpret_cast<PresentFn>(vt[8]);
    vt[8] = reinterpret_cast<void*>(&HookPresent);
    VirtualProtect(&vt[8], sizeof(void*), old, &old);
    Log("Present hook installed\n");
  } else {
    Log("Present hook: probe swap chain failed %08lx\n", hr);
  }
  Release(sc);
  Release(ctx);
  Release(dev);
  DestroyWindow(w);
}

void Start() {
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  const fs::path game(exe);
  g_log = _wfopen((game.parent_path() / L"txkpc_helper.log").c_str(), L"w");
  g_active = (_wcsicmp(game.filename().c_str(), L"TxK-Desktop.exe") == 0 ||
              _wcsicmp(game.filename().c_str(), L"TxK-Desktop.fixed.exe") == 0) &&   // (arena.h: RelaunchFixed)
             !std::getenv("TXKPC_OFF") && !std::getenv("TXKPC_TEST_VR");
  // (TXKPC_TEST_VR=1, tests: the monitor game takes the VR pad path - VR itself needs a headset)
  g_vr_pads = (_wcsicmp(game.filename().c_str(), L"TxK-Stereo-Capture.exe") == 0 || std::getenv("TXKPC_TEST_VR")) &&
             !std::getenv("TXKPC_OFF");
  Log("TxK PC beta helper: %ls, %s\n", game.filename().c_str(),
      g_active ? "menu on" : g_vr_pads ? "VR: pads only" : "forwarding only");
  if (g_vr_pads) {   // (as in monitor mode: the game's import on our function, out of reach of Steam's overlay)
    void* was = nullptr;
    if (HookImport("xinput1_3.dll", "#2", reinterpret_cast<void*>(&GameGetState), &was) ||
        HookImport("xinput1_3.dll", "XInputGetState", reinterpret_cast<void*>(&GameGetState), &was))
      Log("VR: XInputGetState import -> ours\n");
  }
  if (!g_active) return;
  g_udir = game.parent_path().parent_path().parent_path();
  settings::SetDefaultText(kDefaults);
  settings::Load((g_udir / "txkpc_settings.txt").string());
  if (settings::Num("txkpc_states", 1) != 0) arena::Install();   // (before the game's runtime starts: it takes its heap)
  else Log("save states off (setting)\n");
  volume::Init(g_udir, "txkpc");
  Log("settings: %ls\n", (g_udir / "txkpc_settings.txt").c_str());
  InstallMenu();
  ParseTests();
  PatchPrompts();
  InstallCamera();
  probe::Install();
  probe_d3d::Install();
  // TXKPC_TEST_DESKTOP=WxH (tests): the desktop size the game is told (the Deck's 1280x800 on a PC).
  if (const char* e = std::getenv("TXKPC_TEST_DESKTOP"); e && std::sscanf(e, "%dx%d", &g_test_w, &g_test_h) == 2 &&
      HookImport("txk_game_capture.dll", "_TxkDesktopRect@8", reinterpret_cast<void*>(&HookDesktopRect),
                 reinterpret_cast<void**>(&g_real_desktop_rect)))
    Log("desktop size for tests: %dx%d\n", g_test_w, g_test_h);
  {
    void* was = nullptr;
    if (HookImport("xinput1_3.dll", "#2", reinterpret_cast<void*>(&GameGetState), &was) ||
        HookImport("xinput1_3.dll", "XInputGetState", reinterpret_cast<void*>(&GameGetState), &was)) {
      g_xi_slot = FindImport("xinput1_3.dll", "#2");
      if (!g_xi_slot) g_xi_slot = FindImport("xinput1_3.dll", "XInputGetState");
      Log("XInputGetState import -> ours (was %p)\n", was);
      if (std::getenv("TXKPC_TEST_STEAM_DETOUR")) g_detour_later = was;
      if (std::getenv("TXKPC_TEST_OLD_IMPORT")) {   // (tests: the import left on the export, as before)
        DWORD old;
        VirtualProtect(g_xi_slot, sizeof(void*), PAGE_READWRITE, &old);
        *g_xi_slot = was;
        VirtualProtect(g_xi_slot, sizeof(void*), old, &old);
        g_xi_slot = nullptr;
        Log("test: XInputGetState import left on the export\n");
      }
    } else {
      Log("XInputGetState import not found\n");
    }
  }
  if (HookImport("fmod.dll", "FMOD_System_Create", reinterpret_cast<void*>(&HookSysCreate),
                 reinterpret_cast<void**>(&g_real_sys_create)))
    Log("FMOD_System_Create hooked\n");
}

DWORD WINAPI GameGetState(DWORD user, XINPUT_STATE* state) {
  if (!g_active && g_vr_pads) {
    if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
    g_sdl_start = true;   // (no save states in VR: SDL may start at the first call)
    static unsigned calls = 0;
    if (++calls == 1 || calls % 2000 == 0) Log("VR XInputGetState: %u calls\n", calls);
    ReadPad(state);   // (none: an idle pad - still connected)
    return ERROR_SUCCESS;
  }
  if (!g_active) {
    GetStateFn f = RealGetState();
    return f ? f(user, state) : ERROR_DEVICE_NOT_CONNECTED;
  }
  HookPresentOnce();   // (here, not in DllMain: it makes a device and a window)
  static unsigned calls[4];
  if (user < 4 && (++calls[user] == 1 || calls[user] % 2000 == 0))
    Log("XInputGetState(%lu): %u calls, present %llu; %s\n", user, calls[user], (unsigned long long)g_presents,
        AddressSpace().c_str());
  if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
  return GameState(state);
}

}  // namespace

extern "C" {

DWORD WINAPI XInputGetState(DWORD user, XINPUT_STATE* state) { return GameGetState(user, state); }
DWORD WINAPI XInputSetState(DWORD user, void* vib) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, void*)>(Real("XInputSetState"));
  return f ? f(user, vib) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetCapabilities(DWORD user, DWORD flags, void* caps) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, DWORD, void*)>(Real("XInputGetCapabilities"));
  return f ? f(user, flags, caps) : ERROR_DEVICE_NOT_CONNECTED;
}
void WINAPI XInputEnable(BOOL enable) {
  static auto f = reinterpret_cast<void(WINAPI*)(BOOL)>(Real("XInputEnable"));
  if (f) f(enable);
}
DWORD WINAPI XInputGetBatteryInformation(DWORD user, BYTE type, void* info) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, BYTE, void*)>(Real("XInputGetBatteryInformation"));
  return f ? f(user, type, info) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetKeystroke(DWORD user, DWORD reserved, void* key) {
  static auto f = reinterpret_cast<DWORD(WINAPI*)(DWORD, DWORD, void*)>(Real("XInputGetKeystroke"));
  return f ? f(user, reserved, key) : ERROR_DEVICE_NOT_CONNECTED;
}

}  // extern "C"

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(inst);
    Start();
  }
  return TRUE;
}
