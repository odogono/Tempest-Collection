// macos_dock_identity.h - unified macOS Dock & Cmd+Tab identity for launcher-spawned games (ADR 0005).
//
// On macOS, spawned sibling executables (t81, t2k, t3k, txk) run under NSApplicationActivationPolicyAccessory
// when started with --from-launcher so Tempest Collection presents a single Dock / Cmd+Tab identity while
// preserving process isolation, Game Mode (LSSupportsGameMode inherited from TempestCollection.app/Contents/Info.plist),
// and txk's isolated com.apple.security.cs.allow-jit entitlement. Standalone CLI runs without --from-launcher
// remain normal Regular macOS apps.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace macos_dock {

inline constexpr uint64_t kDefaultForwardDebounceNs = 120000000ull;  // 120 ms

// Returns true if argv[1..argc-1] contains the exact "--from-launcher" flag.
// Used before SDL_Init() (notably in t3k_main.cpp, which parses full CLI options after SDL_Init()).
inline bool HasFromLauncherFlag(int argc, const char* const* argv) {
  if (!argv || argc <= 1) return false;
  for (int i = 1; i < argc; ++i) {
    if (argv[i] && std::strcmp(argv[i], "--from-launcher") == 0) return true;
  }
  return false;
}

inline bool IsTruthyEnvValue(const char* value) {
  return value && value[0] != '\0' && std::strcmp(value, "0") != 0;
}

// Returns true when a child game should run as a macOS Accessory app (hidden from Dock / Cmd+Tab).
// Standalone launches (from_launcher == false) always stay Regular; setting TEMPEST_MACOS_REGULAR_CHILD=1
// provides an explicit debug opt-out.
inline bool ShouldUseAccessoryPolicy(bool from_launcher, const char* regular_child_override) {
  return from_launcher && !IsTruthyEnvValue(regular_child_override);
}

inline bool ShouldUseAccessoryPolicy(bool from_launcher) {
  return ShouldUseAccessoryPolicy(from_launcher, std::getenv("TEMPEST_MACOS_REGULAR_CHILD"));
}

// Returns true when the launcher should forward Dock / Cmd+Tab activation to its active child PID.
inline bool ShouldForwardActivationToChild(const char* regular_child_override) {
  return !IsTruthyEnvValue(regular_child_override);
}

inline bool ShouldForwardActivationToChild() {
  return ShouldForwardActivationToChild(std::getenv("TEMPEST_MACOS_REGULAR_CHILD"));
}

// Pure debounce check for launcher -> child activation forwarding.
// prev_ns == 0 means no prior forward has occurred (never debounced).
inline bool ShouldDebounceForward(uint64_t now_ns, uint64_t prev_ns,
                                  uint64_t window_ns = kDefaultForwardDebounceNs) {
  return prev_ns != 0 && now_ns >= prev_ns && (now_ns - prev_ns) < window_ns;
}

// Returns true if `bundle_id` or `exe_name` belongs to Tempest Collection's launcher process.
// Used as a safety guard before an Accessory child forwards Cmd+Q to its parent PID.
inline bool IsTempestLauncherIdentity(const char* bundle_id, const char* exe_name) {
  if (bundle_id && std::strcmp(bundle_id, "io.github.odogono.TempestCollection") == 0) return true;
  if (exe_name && (std::strcmp(exe_name, "TempestCollection") == 0 || std::strcmp(exe_name, "tempest") == 0)) {
    return true;
  }
  return false;
}

#ifdef __APPLE__

// Call BEFORE SDL_Init() in a child game process (t2k, t3k, t81, txk).
// Sets SDL_HINT_MAC_BACKGROUND_APP="1" when running in Accessory mode so SDL3's Cocoa_RegisterApp
// does not promote the process to NSApplicationActivationPolicyRegular.
void ConfigureChildBeforeInit(bool from_launcher);

// Call AFTER SDL_Init() in a child game process.
// Explicitly applies NSApplicationActivationPolicyAccessory when in hidden-Dock mode (bare Mach-O
// binaries otherwise stay at Prohibited when SDL skips Regular) so the window can take key focus.
void ConfigureChildAfterInit(bool from_launcher);

// Registers the child game's main SDL_Window for initial activation and launcher-forwarded raise /
// deminiaturize notifications. Call after SDL_CreateWindow() + initial SDL_SetWindowFullscreen().
void RegisterChildWindow(SDL_Window* win);

// Unregisters child observers and clears the tracked SDL_Window* before SDL_DestroyWindow().
void UnregisterChildWindow();

// Returns true if this child process is running in Accessory (hidden-Dock) mode.
bool IsChildAccessoryMode();

// Terminates the parent Tempest Collection launcher cleanly when Cmd+Q (SDL_EVENT_QUIT) hits an
// Accessory child process, aligning with Dock -> Quit on the launcher (ADR 0005 / #28).
// No-op outside Accessory mode or if the parent PID is not TempestCollection/tempest.
void TerminateParentLauncher();

// Call in the launcher AFTER SDL_Init() and SDL_CreateWindow().
// Installs an NSApplicationDidBecomeActiveNotification observer and a non-destructive
// NSApplicationDelegate forwarding proxy for applicationShouldHandleReopen:hasVisibleWindows:.
void InstallLauncherForwarder();

// Sets (child_pid > 0) or clears (child_pid <= 0) the active child PID tracked by the launcher.
// Cooperatively yields activation on macOS 14+ when starting an Accessory child.
void SetLauncherActiveChild(int child_pid);

// Explicitly forwards activation from the launcher to the active child PID (if any),
// raising and deminiaturizing the child window.
void ForwardActivationToActiveChild();

#else

inline void ConfigureChildBeforeInit(bool) {}
inline void ConfigureChildAfterInit(bool) {}
inline void RegisterChildWindow(SDL_Window*) {}
inline void UnregisterChildWindow() {}
inline bool IsChildAccessoryMode() { return false; }
inline void TerminateParentLauncher() {}
inline void InstallLauncherForwarder() {}
inline void SetLauncherActiveChild(int) {}
inline void ForwardActivationToActiveChild() {}

#endif

// RAII helper ensuring UnregisterChildWindow() runs before SDL_DestroyWindow() on all return paths.
class ScopedChildWindow {
 public:
  explicit ScopedChildWindow(SDL_Window* win) { RegisterChildWindow(win); }
  ~ScopedChildWindow() { UnregisterChildWindow(); }
  ScopedChildWindow(const ScopedChildWindow&) = delete;
  ScopedChildWindow& operator=(const ScopedChildWindow&) = delete;
};

}  // namespace macos_dock
