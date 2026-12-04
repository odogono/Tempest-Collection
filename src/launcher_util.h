// launcher_util.h - testable launcher keyboard modifier guards and macOS Steam shutdown dispatch.
#pragma once

#include <SDL3/SDL.h>

#include <filesystem>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace launcher_util {

// Returns true when any command/control/alt modifier is held (ignoring Shift, CapsLock, NumLock, etc.).
inline bool HasCommandModifier(SDL_Keymod mod) {
  return (mod & (SDL_KMOD_GUI | SDL_KMOD_CTRL | SDL_KMOD_ALT)) != 0;
}

// Returns true for an SDL_EVENT_KEY_DOWN without GUI/Ctrl/Alt modifiers.
inline bool IsPlainKeyDown(const SDL_Event& e) {
  return e.type == SDL_EVENT_KEY_DOWN && !HasCommandModifier(e.key.mod);
}

// Returns true for a non-repeat, unmodified 'S' key press (allowing Shift/CapsLock).
// Rejecting repeat prevents holding S from auto-confirming the Steam-close confirmation prompt.
inline bool IsSteamShortcutKey(const SDL_Event& e) {
  return IsPlainKeyDown(e) && !e.key.repeat && e.key.scancode == SDL_SCANCODE_S;
}

// Ordered candidate paths for the macOS Steam CLI binary (`steam_osx -shutdown`).
// We intentionally avoid `/usr/bin/osascript` / Apple Events: under Hardened Runtime without
// `com.apple.security.automation.apple-events` and `NSAppleEventsUsageDescription`, Apple Events
// fail with errAEEventNotPermitted or raise a macOS Automation TCC prompt behind the borderless
// fullscreen launcher.
inline std::vector<std::filesystem::path> MacSteamBinaryCandidates(const std::filesystem::path& home) {
  std::vector<std::filesystem::path> out;
  if (!home.empty()) {
    out.push_back(home / "Library" / "Application Support" / "Steam" / "Steam.AppBundle" / "Steam" / "Contents" /
                  "MacOS" / "steam_osx");
  }
  out.push_back(std::filesystem::path("/Applications/Steam.app/Contents/MacOS/steam_osx"));
  if (!home.empty()) {
    out.push_back(home / "Applications" / "Steam.app" / "Contents" / "MacOS" / "steam_osx");
  }
  return out;
}

#ifndef _WIN32
// Returns true if `p` resolves to a regular file with execute permission.
inline bool IsExecutableFile(const std::filesystem::path& p) {
  std::error_code ec;
  return std::filesystem::is_regular_file(p, ec) && !ec && ::access(p.c_str(), X_OK) == 0;
}
#endif

// Probes `candidates` in order and invokes `spawn_shutdown(candidate)` on each executable match,
// falling through to remaining candidates if spawning an earlier one fails.
template <class IsExecutableFn, class SpawnShutdownFn>
bool QuitMacSteamWith(const std::vector<std::filesystem::path>& candidates, IsExecutableFn&& is_executable,
                      SpawnShutdownFn&& spawn_shutdown) {
  for (const auto& candidate : candidates) {
    if (!is_executable(candidate)) continue;
    if (spawn_shutdown(candidate)) return true;
  }
  return false;
}

}  // namespace launcher_util
