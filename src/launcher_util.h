// launcher_util.h - testable launcher keyboard modifier guards, folder-reveal helpers, focus-rescan guards,
// and macOS Steam shutdown dispatch.
#pragma once

#include <SDL3/SDL.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace launcher_util {

// Target folder kind for Settings / missing-file picker reveal actions.
enum class RevealKind { None, GameFolder, FirmwareFolder };

struct RevealTarget {
  RevealKind kind = RevealKind::None;
  std::filesystem::path dir;
  bool operator==(const RevealTarget& o) const = default;
};

// Bottom hint label ("A  <action>") when a missing-file picker entry offers direct folder reveal.
inline const char* RevealActionHint(RevealKind kind) {
  switch (kind) {
    case RevealKind::GameFolder: return "OPEN GAME FOLDER";
    case RevealKind::FirmwareFolder: return "OPEN FIRMWARE FOLDER";
    case RevealKind::None:
    default: return "";
  }
}

inline const char* OpenFolderMenuLabel(RevealKind kind) {
#ifdef __APPLE__
  return kind == RevealKind::FirmwareFolder ? "Open Vita firmware folder in Finder" : "Open game folder in Finder";
#else
  return kind == RevealKind::FirmwareFolder ? "Open Vita firmware folder" : "Open game folder";
#endif
}

inline std::string OpeningFolderMessage(RevealKind kind) {
#ifdef __APPLE__
  return kind == RevealKind::FirmwareFolder ? "Opening Vita firmware folder in Finder..."
                                            : "Opening game folder in Finder...";
#else
  return kind == RevealKind::FirmwareFolder ? "Opening Vita firmware folder..." : "Opening game folder...";
#endif
}

inline std::string OpenFolderErrorMessage(RevealKind kind, const std::string& reason) {
  const std::string base =
      kind == RevealKind::FirmwareFolder ? "Could not open Vita firmware folder" : "Could not open game folder";
  return reason.empty() ? base : (base + ": " + reason);
}

// Picks which folder A/Enter reveals for a missing TxK entry:
// - PSN Package missing its licence -> the package's parent folder (licence sits beside the .pkg)
// - Vitamin dump -> the dump's parent folder (fallback: active_game_dir)
// - Missing game (with or without Vita Firmware) -> active_game_dir (guided step 1)
// - Missing Vita Firmware only -> active_firmware_dir (guided step 2)
inline RevealTarget ResolveTxkRevealTarget(bool has_game, bool has_firmware,
                                           const std::filesystem::path& pkg_missing_licence_dir,
                                           const std::filesystem::path& vitamin_dump_parent_dir,
                                           const std::filesystem::path& active_game_dir,
                                           const std::filesystem::path& active_firmware_dir) {
  if (!pkg_missing_licence_dir.empty()) return {RevealKind::GameFolder, pkg_missing_licence_dir};
  if (!has_game && !vitamin_dump_parent_dir.empty()) return {RevealKind::GameFolder, vitamin_dump_parent_dir};
  if (!has_game) return {RevealKind::GameFolder, active_game_dir};
  if (!has_firmware) return {RevealKind::FirmwareFolder, active_firmware_dir};
  return {};
}

// Ensures `dir` exists as a directory and passes it to `open_dir(dir, error)`.
template <class OpenDirFn>
bool EnsureAndOpenDirectory(const std::filesystem::path& dir, OpenDirFn&& open_dir, std::string* error = nullptr) {
  if (dir.empty()) {
    if (error) *error = "folder path is empty";
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) {
    ec.clear();
    std::filesystem::create_directories(dir, ec);
    if (ec) {
      if (error) *error = ec.message();
      return false;
    }
    if (!std::filesystem::is_directory(dir, ec) || ec) {
      if (error) *error = ec ? ec.message() : "path is not a directory";
      return false;
    }
  }
  return open_dir(dir, error);
}

// Returns true when an SDL_EVENT_WINDOW_FOCUS_GAINED in the main loop should rescan game/firmware folders.
// Skipped while a child game process, a Tempest 3000 compression prompt/job, a launch warp, or an import is active;
// allowed while browsing the picker, Settings menu, or MORE LLAMASOFT list.
inline bool ShouldRescanOnFocusGain(bool child_active, bool t3k_prompt_or_job_active, bool launch_warp_active,
                                    bool import_active = false) {
  return !child_active && !t3k_prompt_or_job_active && !launch_warp_active && !import_active;
}

// Snapshot of each game's readiness/reveal state for detecting changes across a focus-gain reload_games().
struct GameStatusSnapshot {
  std::string id;
  std::string status;
  bool store = false;
  RevealKind reveal_kind = RevealKind::None;
  std::filesystem::path reveal_dir;
  bool operator==(const GameStatusSnapshot& o) const = default;
};

inline bool GameStatusesChanged(const std::vector<GameStatusSnapshot>& before,
                                const std::vector<GameStatusSnapshot>& after) {
  return before != after;
}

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
