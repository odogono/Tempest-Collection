// fullscreen_util_test.cpp - unit tests for shared macOS fullscreen hint and toggle key matching.
#include "fullscreen_util.h"

#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

SDL_Event KeyEvent(Uint32 type, SDL_Scancode scancode, SDL_Keymod mod = SDL_KMOD_NONE, bool repeat = false) {
  SDL_Event e{};
  e.type = type;
  e.key.scancode = scancode;
  e.key.mod = mod;
  e.key.repeat = repeat;
  return e;
}

}  // namespace

int main() {
  SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES);
  SDL_ResetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES);
  Expect(SDL_GetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES) == nullptr,
         "SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES starts unset after clearing env and hint");
  fullscreen_util::ConfigureMacFullscreenHints();
#ifdef __APPLE__
  const char* hint = SDL_GetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES);
  Expect(hint != nullptr && std::strcmp(hint, "0") == 0,
         "macOS sets SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES to \"0\"");
#endif

  Expect(fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F11)),
         "F11 key down triggers fullscreen toggle");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F11, SDL_KMOD_NONE, true)),
         "F11 key repeat is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_UP, SDL_SCANCODE_F11)),
         "F11 key up is ignored");

  SDL_Event quit{};
  quit.type = SDL_EVENT_QUIT;
  Expect(!fullscreen_util::IsFullscreenToggleKey(quit), "non-key event is ignored");

  const SDL_Keymod lcmd_lctrl = static_cast<SDL_Keymod>(SDL_KMOD_LGUI | SDL_KMOD_LCTRL);
  const SDL_Keymod rcmd_rctrl = static_cast<SDL_Keymod>(SDL_KMOD_RGUI | SDL_KMOD_RCTRL);
#ifdef __APPLE__
  Expect(fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, lcmd_lctrl)),
         "Cmd+Ctrl+F (left) triggers fullscreen toggle on macOS");
  Expect(fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, rcmd_rctrl)),
         "Cmd+Ctrl+F (right) triggers fullscreen toggle on macOS");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, lcmd_lctrl, true)),
         "Cmd+Ctrl+F key repeat is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(
             KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, static_cast<SDL_Keymod>(lcmd_lctrl | SDL_KMOD_LALT))),
         "Cmd+Ctrl+Alt+F is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(
             KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, static_cast<SDL_Keymod>(lcmd_lctrl | SDL_KMOD_LSHIFT))),
         "Cmd+Ctrl+Shift+F is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, SDL_KMOD_LGUI)),
         "Cmd+F without Ctrl is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, SDL_KMOD_LCTRL)),
         "Ctrl+F without Cmd is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, SDL_KMOD_NONE)),
         "plain F is ignored");
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_G, lcmd_lctrl)),
         "Cmd+Ctrl+G is ignored");
#else
  Expect(!fullscreen_util::IsFullscreenToggleKey(KeyEvent(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F, lcmd_lctrl)),
         "Cmd+Ctrl+F is macOS-only");
  (void)rcmd_rctrl;
#endif

  if (g_failures > 0) {
    std::fprintf(stderr, "fullscreen_util_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("fullscreen_util_test: ok\n");
  return 0;
}
