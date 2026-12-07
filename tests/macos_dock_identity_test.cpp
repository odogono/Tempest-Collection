// macos_dock_identity_test.cpp - unit tests for ADR 0006 macOS Accessory Dock identity helpers.
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>

#include "macos_dock_identity.h"

namespace {

int g_failures = 0;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void TestFromLauncherFlag() {
  Check(!macos_dock::HasFromLauncherFlag(0, nullptr), "null argv should return false");
  const char* argv_only_prog[] = {"t3k"};
  Check(!macos_dock::HasFromLauncherFlag(1, argv_only_prog), "program-only argv should return false");
  const char* argv_standalone[] = {"t3k", "--winsize=640x480", "--from-launcher=1"};
  Check(!macos_dock::HasFromLauncherFlag(3, argv_standalone), "non-exact --from-launcher=1 should return false");
  const char* argv_from_launcher[] = {"t3k", "--winsize=640x480", "--from-launcher", "--userdata=tmp"};
  Check(macos_dock::HasFromLauncherFlag(4, argv_from_launcher), "exact --from-launcher should return true");
}

void TestAccessoryPolicyDecisions() {
  Check(!macos_dock::ShouldUseAccessoryPolicy(false, nullptr), "standalone launch must remain Regular");
  Check(!macos_dock::ShouldUseAccessoryPolicy(false, "0"), "standalone launch with override=0 must remain Regular");
  Check(!macos_dock::ShouldUseAccessoryPolicy(false, "1"), "standalone launch with override=1 must remain Regular");

  Check(macos_dock::ShouldUseAccessoryPolicy(true, nullptr), "--from-launcher with no override uses Accessory");
  Check(macos_dock::ShouldUseAccessoryPolicy(true, ""), "--from-launcher with empty override uses Accessory");
  Check(macos_dock::ShouldUseAccessoryPolicy(true, "0"), "--from-launcher with override=0 uses Accessory");
  Check(!macos_dock::ShouldUseAccessoryPolicy(true, "1"), "--from-launcher with override=1 opts out to Regular");
  Check(!macos_dock::ShouldUseAccessoryPolicy(true, "true"), "--from-launcher with truthy override opts out");

  Check(macos_dock::ShouldForwardActivationToChild(nullptr), "forwarding enabled by default");
  Check(macos_dock::ShouldForwardActivationToChild(""), "forwarding enabled on empty override");
  Check(macos_dock::ShouldForwardActivationToChild("0"), "forwarding enabled on override=0");
  Check(!macos_dock::ShouldForwardActivationToChild("1"), "forwarding disabled on override=1");
}

void TestDebounce() {
  const uint64_t w = macos_dock::kDefaultForwardDebounceNs;
  Check(!macos_dock::ShouldDebounceForward(1000, 0, w), "first forward (prev==0) must never debounce even early");
  Check(macos_dock::ShouldDebounceForward(1000 + w - 1, 1000, w), "within debounce window should debounce");
  Check(!macos_dock::ShouldDebounceForward(1000 + w, 1000, w), "at exact debounce boundary should not debounce");
  Check(!macos_dock::ShouldDebounceForward(1000 + w + 50, 1000, w), "past debounce window should not debounce");
  Check(!macos_dock::ShouldDebounceForward(500, 1000, w), "clock wrap/backwards should not stall forwarding");
}

void TestQuitPropagationDecision() {
  Check(!macos_dock::ShouldTerminateParentOnChildQuit(false, false), "standalone non-app quit must not kill parent");
  Check(!macos_dock::ShouldTerminateParentOnChildQuit(false, true), "standalone Cmd+Q must not kill parent");
  Check(!macos_dock::ShouldTerminateParentOnChildQuit(true, false),
        "Accessory window-close or signal SDL_EVENT_QUIT must return to launcher, not kill parent");
  Check(macos_dock::ShouldTerminateParentOnChildQuit(true, true),
        "Accessory Cmd+Q (app-menu terminate) should propagate quit to parent launcher");
}

void TestLauncherIdentityGuard() {
  Check(macos_dock::IsTempestLauncherIdentity("io.github.odogono.TempestCollection", "TempestCollection"),
        "bundled TempestCollection matches");
  Check(macos_dock::IsTempestLauncherIdentity("io.github.odogono.TempestCollection", nullptr),
        "bundle ID alone matches");
  Check(macos_dock::IsTempestLauncherIdentity("com.example.CustomTempest", nullptr, "com.example.CustomTempest"),
        "custom APP_BUNDLE_ID matching self bundle ID matches");
  Check(!macos_dock::IsTempestLauncherIdentity("com.example.OtherApp", nullptr, "com.example.CustomTempest"),
        "mismatched custom bundle ID must not match");
  Check(macos_dock::IsTempestLauncherIdentity(nullptr, "TempestCollection"), "TempestCollection exe matches");
  Check(macos_dock::IsTempestLauncherIdentity(nullptr, "tempest"), "dev build tempest exe matches");
  Check(!macos_dock::IsTempestLauncherIdentity("com.apple.Terminal", "Terminal"), "Terminal.app must not match");
  Check(!macos_dock::IsTempestLauncherIdentity(nullptr, "zsh"), "shell parent must not match");
  Check(!macos_dock::IsTempestLauncherIdentity(nullptr, nullptr), "null parent metadata must not match");
}

#ifdef __APPLE__
void TestMacBackgroundAppHint() {
  // Ensure debug opt-out is cleared before testing default behavior.
  unsetenv("TEMPEST_MACOS_REGULAR_CHILD");
  SDL_ResetHint(SDL_HINT_MAC_BACKGROUND_APP);

  macos_dock::ConfigureChildBeforeInit(false);
  Check(!macos_dock::IsChildAccessoryMode(), "standalone ConfigureChildBeforeInit leaves Accessory mode off");
  Check(!SDL_GetHintBoolean(SDL_HINT_MAC_BACKGROUND_APP, false),
        "standalone ConfigureChildBeforeInit must not set SDL_HINT_MAC_BACKGROUND_APP");

  macos_dock::ConfigureChildBeforeInit(true);
  Check(macos_dock::IsChildAccessoryMode(), "--from-launcher ConfigureChildBeforeInit enables Accessory mode");
  Check(SDL_GetHintBoolean(SDL_HINT_MAC_BACKGROUND_APP, false),
        "--from-launcher ConfigureChildBeforeInit sets SDL_HINT_MAC_BACKGROUND_APP=1");

  SDL_ResetHint(SDL_HINT_MAC_BACKGROUND_APP);
  setenv("TEMPEST_MACOS_REGULAR_CHILD", "1", 1);
  macos_dock::ConfigureChildBeforeInit(true);
  Check(!macos_dock::IsChildAccessoryMode(), "TEMPEST_MACOS_REGULAR_CHILD=1 disables Accessory mode");
  Check(!SDL_GetHintBoolean(SDL_HINT_MAC_BACKGROUND_APP, false),
        "TEMPEST_MACOS_REGULAR_CHILD=1 leaves SDL_HINT_MAC_BACKGROUND_APP unset");
  unsetenv("TEMPEST_MACOS_REGULAR_CHILD");
}
#endif

}  // namespace

int main() {
  TestFromLauncherFlag();
  TestAccessoryPolicyDecisions();
  TestDebounce();
  TestQuitPropagationDecision();
  TestLauncherIdentityGuard();
#ifdef __APPLE__
  TestMacBackgroundAppHint();
#endif
  if (g_failures != 0) {
    std::fprintf(stderr, "macos_dock_identity_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("macos_dock_identity_test: OK\n");
  return 0;
}
