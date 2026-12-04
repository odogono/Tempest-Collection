// macos_dock_identity.mm - Cocoa implementation of ADR 0005 (Accessory child Dock identity & forwarding).
#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#include "macos_dock_identity.h"

#include <atomic>
#include <unistd.h>

namespace {

NSString* const kRaiseChildNotification = @"io.github.odogono.TempestCollection.RaiseChild";

std::atomic<bool> g_child_accessory_mode{false};
std::atomic<pid_t> g_active_child_pid{0};
std::atomic<bool> g_forward_active{false};
std::atomic<uint64_t> g_last_forward_ns{0};

SDL_Window* g_registered_child_win = nullptr;
id g_child_raise_obs = nil;
id g_child_active_obs = nil;
id g_launcher_active_obs = nil;

void RaiseRegisteredChildWindow() {
  @autoreleasepool {
    if (!g_registered_child_win) return;
    NSWindow* nswin = (__bridge NSWindow*)SDL_GetPointerProperty(
        SDL_GetWindowProperties(g_registered_child_win), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    if (!nswin) return;
    if ([nswin isMiniaturized]) {
      [nswin deminiaturize:nil];
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
    [nswin makeKeyAndOrderFront:nil];
  }
}

void DoForwardToActiveChild() {
  const pid_t pid = g_active_child_pid.load();
  if (pid <= 0 || !g_forward_active.load()) return;

  const uint64_t now = SDL_GetTicksNS();
  const uint64_t prev = g_last_forward_ns.load();
  if (macos_dock::ShouldDebounceForward(now, prev)) return;
  g_last_forward_ns.store(now);

  @autoreleasepool {
    NSRunningApplication* child = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (!child || child.terminated) return;
    if (@available(macOS 14.0, *)) {
      [NSApp yieldActivationToApplication:child];
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [child activateWithOptions:(NSApplicationActivateAllWindows | NSApplicationActivateIgnoringOtherApps)];
#pragma clang diagnostic pop
    NSString* pidStr = [NSString stringWithFormat:@"%d", (int)pid];
    [[NSDistributedNotificationCenter defaultCenter] postNotificationName:kRaiseChildNotification
                                                                   object:pidStr
                                                                 userInfo:nil
                                                       deliverImmediately:YES];
  }
}

}  // namespace

// Non-destructive NSApplicationDelegate proxy that intercepts Dock-icon clicks while a child game
// is running and forwards every other delegate selector (applicationShouldTerminate:, openFile:,
// applicationSupportsSecureRestorableState:, etc.) to SDL3AppDelegate.
@interface TempestLauncherDelegateProxy : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) id<NSApplicationDelegate> inner;
@end

@implementation TempestLauncherDelegateProxy

- (BOOL)applicationShouldHandleReopen:(NSApplication*)sender hasVisibleWindows:(BOOL)flag {
  if (g_active_child_pid.load() > 0 && g_forward_active.load()) {
    DoForwardToActiveChild();
    return NO;
  }
  if (self.inner && [self.inner respondsToSelector:@selector(applicationShouldHandleReopen:hasVisibleWindows:)]) {
    return [self.inner applicationShouldHandleReopen:sender hasVisibleWindows:flag];
  }
  return YES;
}

- (BOOL)respondsToSelector:(SEL)aSelector {
  if (aSelector == @selector(applicationShouldHandleReopen:hasVisibleWindows:)) return YES;
  return [super respondsToSelector:aSelector] || (self.inner && [self.inner respondsToSelector:aSelector]);
}

- (id)forwardingTargetForSelector:(SEL)aSelector {
  if (self.inner && [self.inner respondsToSelector:aSelector]) return self.inner;
  return [super forwardingTargetForSelector:aSelector];
}

@end

static TempestLauncherDelegateProxy* g_delegate_proxy = nil;

namespace macos_dock {

void ConfigureChildBeforeInit(bool from_launcher) {
  const bool want_accessory = ShouldUseAccessoryPolicy(from_launcher);
  g_child_accessory_mode.store(want_accessory);
  if (want_accessory) {
    // Prevent SDL3's Cocoa_RegisterApp from promoting this process to NSApplicationActivationPolicyRegular.
    SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
  }
}

void ConfigureChildAfterInit(bool from_launcher) {
  (void)from_launcher;
  if (!g_child_accessory_mode.load()) return;
  @autoreleasepool {
    if (!NSApp) return;
    // Bare Mach-O executables stay at Prohibited when SDL skips Regular; explicitly promote to
    // Accessory so the game can become active, own key windows, and receive keyboard/mouse/gamepad input.
    if ([NSApp activationPolicy] != NSApplicationActivationPolicyAccessory) {
      [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    }
  }
}

void RegisterChildWindow(SDL_Window* win) {
  g_registered_child_win = win;
  if (!win || !g_child_accessory_mode.load()) return;
  @autoreleasepool {
    RaiseRegisteredChildWindow();
    if (!g_child_raise_obs) {
      NSString* pidStr = [NSString stringWithFormat:@"%d", (int)getpid()];
      g_child_raise_obs = [[NSDistributedNotificationCenter defaultCenter]
          addObserverForName:kRaiseChildNotification
                      object:pidStr
                       queue:[NSOperationQueue mainQueue]
                  usingBlock:^(NSNotification*) {
                    RaiseRegisteredChildWindow();
                  }];
    }
    if (!g_child_active_obs) {
      g_child_active_obs = [[NSNotificationCenter defaultCenter]
          addObserverForName:NSApplicationDidBecomeActiveNotification
                      object:NSApp
                       queue:[NSOperationQueue mainQueue]
                  usingBlock:^(NSNotification*) {
                    RaiseRegisteredChildWindow();
                  }];
    }
  }
}

void UnregisterChildWindow() {
  g_registered_child_win = nullptr;
  @autoreleasepool {
    if (g_child_raise_obs) {
      [[NSDistributedNotificationCenter defaultCenter] removeObserver:g_child_raise_obs];
      g_child_raise_obs = nil;
    }
    if (g_child_active_obs) {
      [[NSNotificationCenter defaultCenter] removeObserver:g_child_active_obs];
      g_child_active_obs = nil;
    }
  }
}

bool IsChildAccessoryMode() {
  return g_child_accessory_mode.load();
}

void TerminateParentLauncher() {
  if (!g_child_accessory_mode.load()) return;
  @autoreleasepool {
    const pid_t ppid = getppid();
    if (ppid <= 1) return;
    NSRunningApplication* parent = [NSRunningApplication runningApplicationWithProcessIdentifier:ppid];
    if (!parent || parent.terminated) return;
    const char* bid = parent.bundleIdentifier ? [parent.bundleIdentifier UTF8String] : nullptr;
    NSString* exeLeaf = parent.executableURL ? [parent.executableURL lastPathComponent] : nil;
    const char* exe = exeLeaf ? [exeLeaf UTF8String] : nullptr;
    if (!IsTempestLauncherIdentity(bid, exe)) return;
    [parent terminate];
  }
}

void InstallLauncherForwarder() {
  @autoreleasepool {
    if (!NSApp) return;
    if (!g_delegate_proxy) {
      g_delegate_proxy = [[TempestLauncherDelegateProxy alloc] init];
      g_delegate_proxy.inner = [NSApp delegate];
      [NSApp setDelegate:g_delegate_proxy];
    }
    if (!g_launcher_active_obs) {
      g_launcher_active_obs = [[NSNotificationCenter defaultCenter]
          addObserverForName:NSApplicationDidBecomeActiveNotification
                      object:NSApp
                       queue:[NSOperationQueue mainQueue]
                  usingBlock:^(NSNotification*) {
                    if (g_active_child_pid.load() > 0 && g_forward_active.load()) {
                      DoForwardToActiveChild();
                    }
                  }];
    }
  }
}

void SetLauncherActiveChild(int child_pid) {
  const bool forward = child_pid > 0 && ShouldForwardActivationToChild();
  g_active_child_pid.store(child_pid > 0 ? static_cast<pid_t>(child_pid) : 0);
  g_forward_active.store(forward);
  g_last_forward_ns.store(0);
  if (forward) {
    @autoreleasepool {
      NSRunningApplication* child =
          [NSRunningApplication runningApplicationWithProcessIdentifier:static_cast<pid_t>(child_pid)];
      if (child && !child.terminated) {
        if (@available(macOS 14.0, *)) {
          [NSApp yieldActivationToApplication:child];
        }
      }
    }
  }
}

void ForwardActivationToActiveChild() {
  DoForwardToActiveChild();
}

}  // namespace macos_dock

#endif
