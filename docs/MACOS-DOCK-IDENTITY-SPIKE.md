# Single macOS Dock Identity for Spawned Game Processes — Spike Report (Issue #34)

- **Date:** 2026-12-04
- **Verdict:** **GO — Option 1 (`NSApplicationActivationPolicyAccessory` on `--from-launcher` children + launcher activation forwarding)**
- **Reference prototype branch:** `spike/macos-dock-identity` (commit `602173e`, unmerged reference code)
- **Architecture decision:** [ADR 0006: Use Accessory activation policy and launcher activation forwarding for macOS child games](adr/0006-macos-accessory-child-dock-identity.md)
- **Follow-up implementation issue:** [#44](https://github.com/odogono/Tempest-Collection/issues/44)
- **Test environment:** Apple Silicon (`arm64`), macOS 27.2.1 (26B131), AppleClang 21.0.0.21000334, SDL 3.4.16, CMake + Ninja, ad-hoc Hardened Runtime (`codesign --sign - --options runtime`)
- **Test assets (local only, never committed):** `tempest.zip` (`t81`), `Tempest 2000 (1994).jag` (`t2k`), `Tempest 3000.mdf`/`.mds` (**Native T3K** `t3k`), USA unpacked TxK `PCSE00397` + system **Vita Firmware** `PSVUPDAT.PUP` (`txk`)

---

## Executive Summary

Giving Tempest Collection a **single unified macOS Dock and `Cmd+Tab` identity** while keeping its multi-process architecture (`TempestCollection`, `t81`, `t2k`, `t3k`, `txk`) is **viable and clean with Option 1** (`NSApplicationActivationPolicyAccessory` + launcher activation forwarding):

1. **Single Dock & `Cmd+Tab` identity verified live:** Launching `t3k` (Metal GPU) or `txk` (MoltenVK + `MAP_JIT`) from `TempestCollection.app` keeps only **one** `Foreground` app (`Tempest Collection`) in the Dock and `Cmd+Tab` switcher; the active game runs as `UIElement` / `Accessory`.
2. **macOS Game Mode stays ON throughout gameplay:** Contrary to the main risk heading into the spike, `gamepolicyd` identifies bare sibling binaries in `Contents/MacOS/` via `TempestCollection.app/Contents/Info.plist` (`labelReason=LSSupportsGameMode (Info.plist)`), and grants `Accessory` borderless-fullscreen (`SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES="0"`) children full `<IdentifiedGameGrant>`, `<FrontmostGrant>`, `<FullScreenGrant>`, and `<ConsoleModeGrant>` assertions—keeping `Game mode status is now on.` continuously past the 15 s hysteresis window.
3. **`Cmd+Tab`, Dock-click, windowed minimize, focus, and `Cmd+Q` all pass live desktop testing:** Launcher activation forwarding (`NSApplicationDidBecomeActiveNotification` + `applicationShouldHandleReopen:` proxy + macOS 14+ `yieldActivationToApplication:` + PID-scoped `NSDistributedNotificationCenter` raise/deminiaturize) hands focus from `TempestCollection` back to the running child in **~41 ms**. `t3k` focus-lost auto-pause, Resume, `Cmd+Ctrl+F` windowed minimize recovery, `Esc → Return to launcher`, and `Cmd+Q` zero-orphan shutdown all work cleanly.
4. **Zero bundle-layout or signing churn:** Option 1 preserves [ADR 0004](adr/0004-macos-app-bundle-paths.md)'s flat `Contents/MacOS/` layout, `tools/package_macos.sh`'s inside-out Hardened Runtime signing, `txk`-only `com.apple.security.cs.allow-jit` isolation, and keeps Apple notarization (#29) free of nested helper `.app` bundles.

---

## 1. Root Cause Analysis (Why Two Dock Icons Appeared)

1. **SDL3 unconditionally promotes apps to `Regular`:** In `third_party/SDL/src/video/cocoa/SDL_cocoaevents.m:522-524`, `Cocoa_RegisterApp()` calls `[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular]` unless `SDL_HINT_MAC_BACKGROUND_APP` is `"1"`. Every spawned sibling binary (`t81`, `t2k`, `t3k`, `txk`) therefore registers a second `Foreground` entry in LaunchServices, the Dock, and `Cmd+Tab`.
2. **`SDL_HINT_MAC_BACKGROUND_APP=1` alone is insufficient for bare binaries:** Skipping `Regular` on a bare Mach-O executable in `Contents/MacOS/` leaves `NSApp.activationPolicy` at `NSApplicationActivationPolicyProhibited` (cannot own a key window or receive keyboard focus). Explicitly calling `[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory]` after `SDL_Init` is required to promote the process to `Accessory` without registering a Dock tile.
3. **SDL3 also overrides `LSUIElement=true` on helper `.app` bundles:** Even under Option 2a (`Contents/Helpers/*.app` with `LSUIElement=true`), omitting `SDL_HINT_MAC_BACKGROUND_APP=1` causes SDL3 to override `LSUIElement` back to `Regular`—which is also why standalone runs (`from_launcher == false`) cleanly opt back into `Regular` policy.
4. **Bare binaries in `Contents/MacOS/` inherit outer `Info.plist` metadata:** Foundation's `[NSBundle mainBundle]` and macOS `gamepolicyd` resolve sibling binaries in `TempestCollection.app/Contents/MacOS/` to `TempestCollection.app/Contents/Info.plist`, inheriting `io.github.odogono.TempestCollection` and `LSSupportsGameMode = true` automatically.
5. **Pre-`SDL_Init` argument parsing caveat in `t3k`:** `src/t3k_main.cpp:289-294` currently calls `SDL_Init()` *before* parsing `argv` for `--from-launcher`. Any production implementation must inspect `argv` for `--from-launcher` before `SDL_Init()` so `SDL_HINT_MAC_BACKGROUND_APP=1` is set before `Cocoa_RegisterApp()`.

---

## 2. Candidate Evaluation Matrix

All four candidates were packaged with `tools/package_macos.sh` / `tools/package_macos_spike.sh` under ad-hoc Hardened Runtime (`codesign --force --sign - --options runtime`), verified with `codesign --verify --deep --strict`, strict `allow-jit` isolation across every Mach-O, and `(cd / && <txk> --check-runtime)`, then probed via `lsappinfo` and `gamepolicyd` across `t3k` (Metal GPU) and `txk` (MoltenVK + `MAP_JIT`) (plus headless `t81` and `t2k` boot checks for helper-bundle path resolution).

| Criterion | **Option 1: Bare `Contents/MacOS/*` + Accessory (Recommended)** | **Option 2a: Hidden Helper `.app` (`LSUIElement=true`)** | **Option 2b: Visible Named Helper `.app` (`Regular`)** | **Option 3: Status Quo (`Contents/MacOS/*` + #25)** |
|---|---|---|---|---|
| **Dock / `Cmd+Tab` Foreground app count** | **1** (`TempestCollection` = `Foreground`, child = `UIElement`) | **1** (`TempestCollection` = `Foreground`, helper = `UIElement`) | **2** (`Tempest Collection` + `Tempest` / `Tempest 2000` / `Tempest 3000` / `TxK`) | **2** (`Tempest Collection` + sibling `Foreground` entry) |
| **macOS Game Mode (`gamepolicyd`)** | **ON** (`IdentifiedGameGrant`, `FrontmostGrant`, `FullScreenGrant`, `ConsoleModeGrant` verified live on `t3k` & `txk`) | `Found game` + `IdentifiedGameGrant` (`LSSupportsGameMode` in helper plist) | `Found game` + `IdentifiedGameGrant` (`LSSupportsGameMode` in helper plist) | `Found game` + `IdentifiedGameGrant` (inherits outer `Info.plist`) |
| **`Cmd+Tab` & Dock-click to active game** | **Pass (~41 ms)** via launcher activation forwarding (`didBecomeActive` + `applicationShouldHandleReopen:` + `yieldActivationToApplication:`) | Same forwarding mechanism as Option 1 | Native (separate `Cmd+Tab` tile per game) | Native (separate `Cmd+Tab` tile per game) |
| **Windowed minimize recovery** | **Pass** (PID-scoped `NSDistributedNotificationCenter` raise + `deminiaturize:`) | Same mechanism as Option 1 | Native (separate Dock tile) | Native (separate Dock tile) |
| **`Cmd+Q` vs `Esc → Return to launcher`** | **Pass** (`Cmd+Q` in Accessory child triggers `SDL_EVENT_QUIT` → terminates parent launcher cleanly, 0 orphans; `Esc → Return to launcher` exits child only) | Same as Option 1 | `Cmd+Q` in child exits only child (returns to launcher); Dock Quit on launcher exits collection (with #28) | Same as Option 2b (baseline without #28 orphaned child on launcher exit) |
| **Standalone CLI (no `--from-launcher`)** | **Pass** (`Regular` / `Foreground` app) | **Pass** (opts back into `Regular` when `--from-launcher` absent) | **Pass** (`Regular` / `Foreground` app) | **Pass** (`Regular` / `Foreground` app) |
| **Hardened Runtime + `allow-jit` isolation + `txk --check-runtime`** | **Pass** (identical to current `package_macos.sh`) | **Pass** (requires inside-out signing of 4 nested `.app`s + `path_util` outer-bundle climbing) | **Pass** (same nested-bundle packaging/signing cost as 2a) | **Pass** (baseline) |
| **ADR 0004 & #29 Notarization impact** | **Zero layout change**; no nested `.app` bundles | Amends ADR 0004 (`Contents/Helpers/*.app`); requires nested-bundle notarization discipline (TN3127) | Amends ADR 0004 (`Contents/Helpers/*.app`); same TN3127 scope as 2a | Zero layout change |

### Verdict: Why Option 1 Wins Over 2a, 2b, and 3

- **Option 1 vs. Option 2a:** Option 2a adds nested bundle packaging (`Contents/Helpers/*.app`), `path_util` outer-bundle climbing, per-helper `Info.plist`/`AppIcon.icns` generation, and nested inside-out signing—yet delivers **zero** user-visible advantage once Option 1 proved that bare `Contents/MacOS/*` binaries inherit `LSSupportsGameMode` and sustain full Game Mode as `Accessory` processes.
- **Option 1 vs. Option 2b & Option 3:** Because Option 1 passed every single hard Go/No-Go gate (Game Mode, borderless fullscreen, focus forwarding, windowed minimize recovery, `Cmd+Q` cleanup, standalone runs, Hardened Runtime), there is no need to fall back to a two-Dock-icon compromise.

---

## 3. Live Desktop Verification Log (Option 1)

Verified interactively on Apple Silicon macOS 27.2.1 with `dist/spike/option1-accessory/TempestCollection.app` (`t3k` Metal GPU + relative mouse + focus-lost auto-pause, and `txk` MoltenVK + `MAP_JIT`):

### 3.1 `Tempest 3000` (`t3k`) — Fullscreen, Game Mode, `Cmd+Tab` Round-Trip, Windowed Minimize, Return to Launcher

- **`lsappinfo` while playing:**
  - `TempestCollection` (`pid=13417`): `type="Foreground"`, `bundleID="io.github.odogono.TempestCollection"`.
  - `t3k` (`pid=14204`): `type="UIElement"`, `(in front)`, `bundleID="io.github.odogono.TempestCollection"`.
- **`gamepolicyd` lifecycle (`subsystem == "com.apple.gamepolicyd"`):**
  - `16:07:41.461`: Launcher (`pid=13417`) entered borderless fullscreen → acquired `<FrontmostGrant>`, `<FullScreenGrant>`, `<ConsoleModeGrant>`, `Enabled DPS`, `Game mode status is now on.`
  - `16:08:55.691–16:08:56.326`: `t3k` (`pid=14204`, `UIElement`) started → `Found game GameProcess(Optional("t3k"), pid=14204, labelReason=LSSupportsGameMode (Info.plist))` → acquired `<IdentifiedGameGrant>`, `<FrontmostGrant>`, `<FullScreenGrant>`, `<ConsoleModeGrant>`; launcher released `<FrontmostGrant>`/`<ConsoleModeGrant>`. **Game Mode remained continuously ON for 46 s** (`16:08:56 → 16:09:42`, well past the 15 s hysteresis timer).
  - `16:09:42.454`: User `Cmd+Tab`bed away → `t3k` lost `<FrontmostGrant>`, `Game mode status is now paused.`, and `t3k` cleanly auto-paused on `SDL_EVENT_WINDOW_FOCUS_LOST` (`TEMPEST 3000 / SETTINGS - game paused`).
  - `16:09:45.036 → 16:09:45.077` (**41 ms**): User `Cmd+Tab`bed back to `Tempest Collection` → launcher received activation, forwarded to `t3k` (`pid=14204`), and `t3k` immediately re-acquired `<FrontmostGrant>` + `<ConsoleModeGrant>` on top of the launcher, returning straight to the paused `Tempest 3000` window with Game Mode ON.
  - **Interactive checks passed:** Resume from pause menu, keyboard/mouse/gamepad input, `Cmd+Ctrl+F` windowed mode + minimize → Dock-click deminiaturize recovery, and `Esc → Return to launcher` (at `16:13:16.811`, launcher `pid=17677` immediately reclaimed `<FrontmostGrant>` + `<ConsoleModeGrant>` + `Game mode status is now on.`).

### 3.2 `TxK` (`txk`) — MoltenVK + `MAP_JIT`, Game Mode, `Cmd+Tab`, and `Cmd+Q` Cleanup

- **`gamepolicyd` lifecycle (`subsystem == "com.apple.gamepolicyd"`):**
  - `16:13:22.315–16:13:23.484`: `txk` (`pid=17941`, `UIElement`) started → `Found game GameProcess(Optional("txk"), pid=17941, labelReason=LSSupportsGameMode (Info.plist))` → acquired `<IdentifiedGameGrant>`, `<FrontmostGrant>`, `<FullScreenGrant>`, `<ConsoleModeGrant>` while launcher released `<FrontmostGrant>`/`<ConsoleModeGrant>`.
  - `16:13:26.255–16:13:27.573`: `Cmd+Tab` away and back → launcher forwarded activation straight back to `txk` (`pid=17941`), re-acquiring `<FrontmostGrant>` + `<ConsoleModeGrant>`.
  - `16:13:35.163`: `Cmd+Ctrl+F` windowed toggle cleanly invalidated `<FullScreenGrant>` as expected.
  - `16:13:46.749–16:13:47.003`: `Cmd+Q` terminated both `txk` (`pid=17941`) and `TempestCollection` (`pid=17677`) → `Games is now [:]`, `Game mode disabled.`, `Game mode status is now off.`, and **`ps` confirmed 0 running/orphan processes**.

---

## 4. Hardened Runtime, Entitlement Isolation & TN3127 Notarization Audit

- **Option 1 signing & notarization impact (for #29):**
  - Keeps [ADR 0004](adr/0004-macos-app-bundle-paths.md)'s exact bundle layout (`Contents/MacOS/{TempestCollection,t81,t2k,t3k,txk}`, `Contents/Frameworks/*.dylib`, `Contents/Resources/`).
  - Inside-out signing order in `tools/package_macos.sh` is unchanged (`Frameworks/*.dylib` → `t2k`, `t3k`, `t81` → `txk` with `tools/macos/txk.entitlements` → outer `.app`).
  - `codesign --verify --deep --strict`, strict `com.apple.security.cs.allow-jit` isolation (present **only** on `Contents/MacOS/txk`), and `(cd / && Contents/MacOS/txk --check-runtime)` (`MAP_JIT=ok`) all pass under `--hardened-runtime`.
  - **No custom `Info.plist` key is required in production:** Unlike the spike packager (which added `TempestChildActivationPolicy=accessory` only so one binary set could toggle between Option 1 and Option 3), production builds can simply enable `Accessory` mode on macOS whenever `--from-launcher` is passed (with an optional debug env opt-out such as `TEMPEST_MACOS_REGULAR_CHILD=1`).
- **TN3127 nested-bundle audit (recorded for completeness):**
  - Prototype Option 2a/2b also verified Apple's "Placing Content in a Bundle" / TN3127 rules for `Contents/Helpers/*.app`: hierarchical bundle IDs (`io.github.odogono.TempestCollection.{t81,t2k,t3k,txk}`), shared parent `Contents/Frameworks/` (zero dylib duplication since all 4 dylibs load via `dlopen`), and strict inside-out signing (`Contents/Frameworks/*.dylib` → each `Contents/Helpers/*.app` with `--options runtime --timestamp` and per-helper entitlements → outer `.app`). Because Option 1 achieves full parity without nested bundles, we do not take on this extra complexity.

---

## 5. Production Implementation Caveats & Impact on Related Issues

1. **Order of `argv` parsing in `src/t3k_main.cpp`:** Scan `argv` for `--from-launcher` *before* calling `SDL_Init()` so `SDL_HINT_MAC_BACKGROUND_APP=1` is active during `Cocoa_RegisterApp()`.
2. **Non-destructive `NSApplicationDelegate` wrapping:** SDL3 installs `SDL3AppDelegate` as `[NSApp delegate]` to translate `applicationShouldTerminate:` into `SDL_EVENT_QUIT` and handle file drops (`application:openFile:`). The launcher's `applicationShouldHandleReopen:hasVisibleWindows:` handler must use a forwarding proxy (`forwardingTargetForSelector:` + `respondsToSelector:`) rather than replacing `SDL3AppDelegate`.
3. **Cooperative activation + minimize recovery:** Pair macOS 14+ `[NSApp yieldActivationToApplication:child]` + `[child activateWithOptions:...]` with a PID-scoped `NSDistributedNotificationCenter` ping so the child explicitly deminiaturizes (`[nswin deminiaturize:nil]`) and calls `[nswin makeKeyAndOrderFront:nil]` when the user clicks the Dock icon while a windowed game is minimized.
4. **Coordination with #28 (`Cmd+Q` / Dock Quit cleanup):** Under `Accessory` mode, `Cmd+Q` pressed while focused on the child is dispatched by AppKit to the child's SDL3-synthesized menu (`SDL_EVENT_QUIT`), while Dock → Quit hits the launcher (`SDL_EVENT_QUIT`). Pairing #28's launcher-side child termination on `SDL_EVENT_QUIT` with child-side parent termination (`[NSRunningApplication runningApplicationWithProcessIdentifier:getppid()] terminate`) on `SDL_EVENT_QUIT` guarantees `Cmd+Q` and Dock → Quit consistently exit the whole collection cleanly while `Esc → Return to launcher` (`menu::kQuit`) returns to the launcher.
5. **Impact on #25 (1024×1024 icon & `SDL_SetWindowIcon`):** #25's native `1024×1024` macOS `AppIcon.icns` remains essential for `TempestCollection.app` in Finder, Spotlight, and the Dock, and calling `SDL_SetWindowIcon` in all four games remains useful for **standalone CLI launches** (without `--from-launcher`), though spawned bundled games will no longer display a second Dock tile once [#44](https://github.com/odogono/Tempest-Collection/issues/44) lands.

---

## 6. Follow-Ups

- **Implemented next:** [#44 — macOS: unify Dock and Cmd+Tab identity for spawned games via Accessory activation policy](https://github.com/odogono/Tempest-Collection/issues/44)
- **Related issues:** [#25](https://github.com/odogono/Tempest-Collection/issues/25) (native 1024×1024 `AppIcon.icns` + standalone CLI window icons), [#28](https://github.com/odogono/Tempest-Collection/issues/28) (launcher-quit child cleanup), [#29](https://github.com/odogono/Tempest-Collection/issues/29) (Developer ID `--timestamp` + notarization, kept flat with zero nested `.app` bundles).
