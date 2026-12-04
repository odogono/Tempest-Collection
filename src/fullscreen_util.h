// fullscreen_util.h - shared macOS borderless-fullscreen hint and fullscreen-toggle shortcut matching.
#pragma once

#include <SDL3/SDL.h>

namespace fullscreen_util {

// On macOS, SDL3 defaults SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES to "1", which puts fullscreen windows
// into dedicated Mission Control Spaces with a slow swipe animation. Disabling Spaces across both the
// launcher and all four game executables keeps the fullscreen launcher seamlessly underneath spawned
// games with instant focus transitions on launch and exit. Call before SDL_Init().
inline void ConfigureMacFullscreenHints() {
#ifdef __APPLE__
  SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
#endif
}

// Returns true for non-repeat fullscreen toggle key presses: F11 on all platforms, and Cmd+Ctrl+F
// (without Alt or Shift) on macOS.
inline bool IsFullscreenToggleKey(const SDL_Event& e) {
  if (e.type != SDL_EVENT_KEY_DOWN || e.key.repeat) return false;
  if (e.key.scancode == SDL_SCANCODE_F11) return true;
#ifdef __APPLE__
  if (e.key.scancode == SDL_SCANCODE_F &&
      (e.key.mod & SDL_KMOD_GUI) &&
      (e.key.mod & SDL_KMOD_CTRL) &&
      !(e.key.mod & (SDL_KMOD_ALT | SDL_KMOD_SHIFT))) {
    return true;
  }
#endif
  return false;
}

}  // namespace fullscreen_util
