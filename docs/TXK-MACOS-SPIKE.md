# TxK (`txk` / Vita3K) on macOS Apple Silicon — Spike Report (Issue #7)

- **Date:** 2026-12-03
- **Verdict:** **GO**
- **Reference prototype branch:** `spike/txk-vulkan-prototype` (commit `816bdeb`, unmerged reference code)
- **Architecture decision:** [ADR 0002: Offscreen Vulkan via direct MoltenVK and staging readback](adr/0002-txk-macos-vulkan-moltenvk-readback.md)
- **Test environment:** Apple Silicon (`arm64`, Apple M5 GPU), macOS 27.2.1 (26B131), AppleClang 21.0.0.21000334, CMake + Ninja, no LunarG Vulkan SDK / no Homebrew `molten-vk` or `vulkan-loader` installed
- **Test assets (local only, never committed):** USA unpacked title folder `PCSE00397`, system **Vita Firmware** `PSVUPDAT.PUP` (no `PSP2UPDAT.PUP` font package)

---

## Executive Summary

Running TxK via `vita3k-libretro` on macOS Apple Silicon is **viable with no upstream blockers**.

1. **Core build:** Pinned `WizzardSK/vita3k-libretro @ 29ad0e79` plus all 6 repo patches in `third_party/patches/vita3k-libretro/` compiles and links cleanly into a self-contained arm64 `vita3k_libretro.dylib` with **zero additional patches** and **zero Homebrew runtime dependencies**.
2. **Vulkan/MoltenVK host path:** Loading Vita3K's SHA-256-pinned `libMoltenVK.dylib` (v1.4.1) **directly** via `SDL_LoadObject` (no Khronos `libvulkan.1.dylib`, no `MoltenVK_icd.json`, no Vulkan SDK) and reading frames back from `set_image` through a staging buffer into `lr::Frame` runs TxK at a locked **60.0 fps** at both 1x (`960×544`) and 2x (`1920×1088`) internal resolution with full 48 kHz stereo audio, **Prompt Patching**, Patch 5 point sprites, and PSN player name (`sceNpManagerGetNpId`) all working.
3. **Apple Silicon JIT & signing:** Plain ad-hoc signing (`codesign --sign -`) works out of the box; hardened runtime (`--options runtime`) requires `com.apple.security.cs.allow-jit` (verified empirically: missing it causes `SIGTRAP` exit 133 on Dynarmic/oaknut `MAP_JIT` allocation), plus `com.apple.security.cs.disable-library-validation` whenever loading ad-hoc/differently-signed dylibs.

---

## 1. `vita3k-libretro` Build & Patch Compatibility (`29ad0e79` + 6 patches)

Upstream `WizzardSK/vita3k-libretro @ 29ad0e79` already ships a `ci-macos-arm64` CMake preset and `.github/workflows/libretro.yml` macOS arm64 job. Configuring with the same flags (via prototype `tools/build_vita3k.sh`):

```bash
CMAKE_POLICY_VERSION_MINIMUM=3.5 \
cmake -S third_party/vita3k-libretro -B build_vita3k -G "Ninja Multi-Config" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DBUILD_LIBRETRO=ON \
  -DFORCE_BUILD_OPENSSL_MAC=ON \
  -DVITA3K_FORCE_CUSTOM_BOOST=ON
cmake --build build_vita3k --config Release --target vita3k_libretro
```

### Build Results & Binary Audit

- **Result:** Succeeded cleanly (`1037/1037` targets) in ~2.5 minutes with **zero errors** and **zero new patches**. (`CMAKE_POLICY_VERSION_MINIMUM=3.5` is needed for CMake 4.x compatibility with older submodule `CMakeLists.txt` files, matching `tools/build_vita3k.bat`.)
- **Core artifact:** `build_vita3k/lib/Release/vita3k_libretro.dylib` (49 MB unstripped, `arm64`). `otool -L` confirms it links **only** `/usr/lib/*` and `/System/Library/Frameworks/*` (Boost 1.89 and OpenSSL are linked statically).
- **MoltenVK artifact:** Vita3K's `external/CMakeLists.txt` automatically downloads and SHA-256-verifies MoltenVK **v1.4.1** into `build_vita3k/external/MoltenVK/dylib/macOS/libMoltenVK.dylib` (10 MB universal `x86_64 arm64`, links only macOS system frameworks, exports `_vkGetInstanceProcAddr` directly).
- **Symbol exports (`nm -gU`):** All standard `retro_*` entry points and all four custom exports (`_llama_vita_read`, `_llama_vita_write`, `_llama_vita_next_range`, `_llama_vita_set_user_name`) are exported cleanly.

### Patch-by-Patch Status

| Patch | Purpose | macOS arm64 / Vulkan Status |
|---|---|---|
| `0001` | Windows MSVC OpenSSL `no-asm` | Applies cleanly; guarded by `if(MSVC AND BUILD_LIBRETRO)` (no-op on macOS). |
| `0002` | `VITA3K_AUTO_OK_DIALOG` auto-dismiss | Applies & compiles cleanly; already has `#else getenv("VITA3K_AUTO_OK_DIALOG")`. |
| `0003` | `llama_vita_read` / `llama_vita_next_range` | Applies, compiles, exported, and verified live at runtime. |
| `0004` | `llama_vita_write` (**Prompt Patching**) | Applies, compiles, exported, and verified live on `PCSE00397` (4 `SELECT` strings + 32 button-symbol strings rewritten). |
| `0005` | Point sprites scaled by `res_multiplier` | Applies & compiles cleanly; already patches `vulkan/scene.cpp` and `spirv_recompiler.cpp`. Verified visually at 2x (`1920×1088`): starfield, particles, and shots scale properly. |
| `0006` | `VITA3K_NP_ONLINE` + `llama_vita_set_user_name` | Applies & compiles cleanly; already has `#else getenv("VITA3K_NP_ONLINE")`. Verified live (`sceNpManagerGetNpId: Player`). |

---

## 2. `RETRO_HW_CONTEXT_VULKAN` + MoltenVK Host Design & Prototype

Upstream `vita3k-libretro` sets `k_opengl_available = false` under `#ifdef __APPLE__` and requires `RETRO_HW_CONTEXT_VULKAN` plus `RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN` (v1: `get_application_info`, `create_device`) and `RETRO_HW_RENDER_INTERFACE_VULKAN`.

### Verified Host Architecture (`spike/txk-vulkan-prototype`, `816bdeb`)

1. **Direct `libMoltenVK.dylib` loading:** `lr_host` loads `libMoltenVK.dylib` next to `txk` (or `LR_MOLTENVK_PATH`) via `SDL_LoadObject` and resolves `vkGetInstanceProcAddr` via `SDL_LoadFunction` (compiled with `VK_NO_PROTOTYPES`—no build-time Vulkan linkage).
2. **Instance & device negotiation:**
   - Creates a `VkInstance` (Vulkan 1.1) with `VK_KHR_surface`, `VK_KHR_get_physical_device_properties2`, and `VK_KHR_portability_enumeration` (`VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`). `VK_KHR_surface` is required because Vita3K's `required_device_extensions` includes `VK_KHR_swapchain` even for offscreen contexts (`surface = VK_NULL_HANDLE`).
   - Passes `VK_KHR_portability_subset` into Vita3K's `create_device(..., surface = VK_NULL_HANDLE, ...)` callback. On Apple M5 + MoltenVK 1.4.1, Vita3K created the `VkDevice` with 14 extensions enabled (including `VK_KHR_buffer_device_address`, `VK_EXT_external_memory_host`, `VK_EXT_fragment_shader_interlock`).
3. **Offscreen staging readback into `lr::Frame`:**
   - Presentation images created by Vita3K are `VK_FORMAT_R8G8B8A8_UNORM` with `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` and delivered in `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL` via `set_image`.
   - On `VideoCb(RETRO_HW_FRAME_BUFFER_VALID, w, h, 0)`, `lr_host` transitions `image->create_info.image` to `TRANSFER_SRC_OPTIMAL`, runs `vkCmdCopyImageToBuffer` into a persistently mapped `HOST_VISIBLE | HOST_COHERENT` staging buffer, transitions back, submits under `queue_mutex` (`lock_queue`/`unlock_queue`), waits on a fence, and swizzles RGBA → `XRGB8888` into `lr::Frame` (no vertical flip since `bottom_left_origin == false`).
   - `txk_main.cpp` required only 3 tiny portability changes: guarding `#include <windows.h>`, using POSIX `setenv` instead of `SetEnvironmentVariableA`, and loading `vita3k_libretro.dylib`.
4. **Header decoupling note for production:** The prototype gates Vulkan code behind `LR_HOST_VULKAN` and includes Vulkan headers from `third_party/vita3k-libretro/...` so `t81` stays unaffected when `vita3k-libretro` is not cloned. In the production PR, either keep `LR_HOST_VULKAN` gated on the `txk` target or vendor `libretro_vulkan.h` (MIT) alongside the Vulkan headers.

### Empirical Runtime Measurements (`PCSE00397` + `PSVUPDAT.PUP`)

| Run | Resolution | Duration / Frames | New Frames | Audio | Visual / Patch Verification |
|---|---|---|---|---|---|
| 1x default (`double-buffer`) | `960×544` | 30.0s / 1800 frames | 600/600 per 10s (60.0 fps) | 48 kHz stereo, 26.53s, RMS 7243, peak 32768 | Crisp title screen, `PRESS LB FOR OPTIONS` (**Prompt Patching**), live Pure Mode Level 1 gameplay, clean `Unload()` |
| 2x (`vita3k_resolution_multiplier=2`) | `1920×1088` | 10.0s / 600 frames | 600/600 (60.0 fps) | Active (`SpaceisEverything.at9` loaded) | Razor-sharp 1088p title & gameplay; Patch 5 point sprites (starfield, red shots, bloom particles) scaled cleanly |
| `vita3k_memory_mapping=disabled` | `960×544` | 5.0s / 300 frames | 60.0 fps | Active | Clean title render; **0** `EXC_BAD_ACCESS` / `handle_access_violation` messages (see Caveat #2) |

---

## 3. Apple Silicon JIT, Signing & Runtime Caveats

### 3.1 JIT & Code-Signing Verification Matrix

Vita3K's arm64 Dynarmic backend (`external/dynarmic/externals/oaknut/include/oaknut/code_block.hpp`) already uses `mmap(..., MAP_JIT)` and `pthread_jit_write_protect_np(0/1)`. Empirical testing of `build/txk` + ad-hoc signed `vita3k_libretro.dylib` & `libMoltenVK.dylib` across all 5 signing modes:

| Case | `txk` Signing & Entitlements | Exit Code | Outcome |
|---|---|---|---|
| 1 | Plain ad-hoc (`codesign --force --sign -`) | `0` | **PASS** — `MAP_JIT` and `dlopen` succeed; boots & runs `PCSE00397`. |
| 2 | Hardened runtime (`--options runtime`), no entitlements | `1` | **FAIL** at `dlopen(vita3k_libretro.dylib)`: `mapping process and mapped file (non-platform) have different Team IDs`. |
| 3 | Hardened runtime + `com.apple.security.cs.allow-jit` only | `1` | **FAIL** at `dlopen(vita3k_libretro.dylib)` (same library validation failure with ad-hoc dylibs). |
| 4 | Hardened runtime + `allow-jit` + `disable-library-validation` | `0` | **PASS** — `dlopen`, `MAP_JIT`, MoltenVK, and TxK boot cleanly. |
| 5 | Hardened runtime + `disable-library-validation` only (**no** `allow-jit`) | `133` (`SIGTRAP`) | **CRASH** (`Trace/BPT trap: 5`) right at `Creating main thread` when Dynarmic/oaknut calls `mmap(..., MAP_JIT)`. |

**Takeaway:**
- For local ad-hoc bundles (Issue #8's current `codesign --deep --force --sign -`), **no special entitlements are required** for `txk` to run.
- For hardened runtime / future Apple notarization (`--options runtime`), `txk` **must** carry `com.apple.security.cs.allow-jit`. If `vita3k_libretro.dylib` and `libMoltenVK.dylib` are signed with the same Developer ID Team ID inside the `.app`, `com.apple.security.cs.disable-library-validation` is only needed if loading differently-signed/ad-hoc dylibs.

### 3.2 Caveats to Address in the Production Port

1. **Apple Silicon 16 KB host page vs Vita 4 KB guest page write-protect trap storm (`vita3k_memory_mapping`):**
   - With Vita3K's default `vita3k_memory_mapping=double-buffer`, `mprotect` protects whole 16 KB host pages on Apple Silicon, causing adjacent 4 KB guest sub-pages outside `protect_tree` to trap into `handle_access_violation` (`vita3k/mem/src/mem.cpp:307`), emitting continuous `Unhandled EXC_BAD_ACCESS` / `Unhandled write protected region was valid` stderr spam (~800 KB in 30 seconds).
   - Setting `vita3k_memory_mapping=disabled` eliminated every single trap (`exc_count=0`, `writeprot_count=0`) while rendering cleanly. The production port should test extended gameplay with `vita3k_memory_mapping=disabled` and consider making it the macOS default in `txk_settings.txt`.
2. **Duplicate Objective-C SDL3 class warnings:**
   - Both `txk` and `vita3k_libretro.dylib` statically embed SDL `release-3.4.16`, causing the Objective-C runtime to print `Class SDL3... is implemented in both txk and vita3k_libretro.dylib` on `dlopen`. Because both currently use identical SDL `3.4.16`, no crashes occurred in headless testing, but if either side later upgrades SDL independently this becomes an ABI hazard—and windowed Cocoa interaction should be tested explicitly in the production PR. Mitigation options for production: disable SDL's Cocoa video backend in the `vita3k_libretro` macOS build (if Vita3K doesn't require it for `BUILD_LIBRETRO=ON`) or keep both pinned to the same SDL3 tag.
3. **Vita Firmware (`PSVUPDAT.PUP` vs `PSP2UPDAT.PUP`) & **PSN Package** handling:**
   - `PlaceFirmware` in `src/txk_main.cpp` already uses portable `std::filesystem::create_hard_link` with `copy_file` fallback.
   - TxK (`PCSE00397`) boots and renders all title, HUD, and gameplay text cleanly with `PSVUPDAT.PUP` alone (no `PSP2UPDAT.PUP` font package needed for in-game rendering; `PSP2UPDAT.PUP` only affects Vita OS dialogs if ever shown).
   - Notice `txk_main.cpp` currently puts `system/` under `base / "system"` (`SDL_GetBasePath()`). Inside a read-only or signed `.app` bundle (`Contents/MacOS/`), writing `system/vita3k/` next to the executable will fail or invalidate the signature—Issue #8 / the packaging follow-up must resolve `system/` alongside writable `userdata/` (e.g., `~/Library/Application Support/TempestCollection/system`).
4. **MoltenVK minor log noise:**
   - MoltenVK logs 3 benign startup warnings (`VK_ERROR_FEATURE_NOT_PRESENT: Metal does not support disabling primitive restart`) and `294 MB of GPU memory still allocated` at teardown (upstream Vita3K `context_destroy` ordering). Neither caused visible artifacts or crashes; teardown order should be double-checked in the production PR.
5. **Untested interactive paths left for the production port:**
   - Headless `--shot` / `--wav` / `--press` paths were verified; live windowed Cocoa `SDL_Renderer` presentation, fullscreen `F11`, macOS gamepad/keyboard/mouse-touch input (`SetTouch`), `txk_menu` UI (`--winshot` / `--menu`), and `.pkg` + zRIF **PSN Package** installation should be verified in the implementation PR.

---

## 4. Drafts for GitHub (Awaiting Review Before Posting)

### 4.1 Draft Comment for Issue #7

```markdown
## Spike Outcome: **GO**

Full findings and empirical measurements are documented in `docs/TXK-MACOS-SPIKE.md` and `docs/adr/0002-txk-macos-vulkan-moltenvk-readback.md` (with a working reference prototype on branch `spike/txk-vulkan-prototype`).

### Summary of Acceptance Criteria
- [x] **`vita3k-libretro` (`29ad0e79` + all 6 repo patches) compiles cleanly on macOS arm64**: Built `vita3k_libretro.dylib` (49 MB arm64, zero Homebrew runtime dependencies) with AppleClang 21 + Ninja Multi-Config (`FORCE_BUILD_OPENSSL_MAC=ON`, `VITA3K_FORCE_CUSTOM_BOOST=ON`, `BUILD_LIBRETRO=ON`, `CMAKE_POLICY_VERSION_MINIMUM=3.5`). Zero extra patches required; all 4 `llama_vita_*` exports and Patch 5 Vulkan point-sprite scaling verified live.
- [x] **`RETRO_HW_CONTEXT_VULKAN` + MoltenVK host path prototyped**: Loads Vita3K's pinned `libMoltenVK.dylib` (v1.4.1) **directly** via `SDL_LoadObject` (no Khronos `libvulkan`, no `MoltenVK_icd.json`, no Vulkan SDK install required), negotiates a Vulkan 1.1 offscreen device (`VK_KHR_surface`, `VK_KHR_portability_enumeration`, `VK_KHR_portability_subset`), and reads `set_image` frames back through a staging buffer into `lr::Frame` (`XRGB8888`). Verified end-to-end against USA TxK (`PCSE00397`) + `PSVUPDAT.PUP` at 60.0 fps in both 1x (`960×544`) and 2x (`1920×1088`), with 48 kHz stereo audio, **Prompt Patching**, Patch 5 point sprites, and PSN player name working.
- [x] **Apple Silicon JIT, signing & caveats identified**:
  - Plain ad-hoc signing (`codesign --sign -`) works with no extra entitlements.
  - Hardened runtime (`--options runtime`) requires `com.apple.security.cs.allow-jit` (verified: omitting it crashes `SIGTRAP` exit 133 at Dynarmic/oaknut `MAP_JIT` allocation), plus `com.apple.security.cs.disable-library-validation` when loading ad-hoc/differently-signed dylibs.
  - Key macOS caveats documented: 16 KB host page write-protect trap storm with `vita3k_memory_mapping=double-buffer` (silenced cleanly with `vita3k_memory_mapping=disabled`), duplicate Objective-C SDL3 3.4.16 class warnings on `dlopen`, writable `system/vita3k/` path resolution inside `.app` bundles, and confirming `PSVUPDAT.PUP` alone suffices for TxK text rendering (`PSP2UPDAT.PUP` optional).
- [x] **Go / No-Go & follow-up tickets**: **GO** — split into two follow-up implementation tickets:
  1. Native macOS arm64 build & runtime for TxK (`txk`, `vita3k_libretro.dylib`, `lr_host` Vulkan/MoltenVK)
  2. Integrate TxK, MoltenVK, writable `system/` path, and JIT entitlements into macOS launcher (#6) & `.app` bundle (#8)
```

---

### 4.2 Draft Follow-Up Ticket 1

**Title:** `Native macOS arm64 build & runtime for TxK (txk, vita3k_libretro.dylib, lr_host Vulkan/MoltenVK)`  
**Labels:** `ready-for-agent`  
**Blocked by:** `#5` (closed), `#7`

```markdown
## What to build

Implement the production macOS Apple Silicon port of TxK (`txk`), building on the findings and reference prototype from #7 (`docs/TXK-MACOS-SPIKE.md`, `docs/adr/0002-txk-macos-vulkan-moltenvk-readback.md`, branch `spike/txk-vulkan-prototype`):

1. Add `tools/build_vita3k.sh` to build `vita3k_libretro.dylib` from `third_party/vita3k-libretro` (`29ad0e79` + 6 repo patches) using `Ninja Multi-Config`, AppleClang, static Boost (`VITA3K_FORCE_CUSTOM_BOOST=ON`), and static OpenSSL (`FORCE_BUILD_OPENSSL_MAC=ON`).
2. Implement the macOS `RETRO_HW_CONTEXT_VULKAN` + direct `libMoltenVK.dylib` offscreen staging readback path in `src/lr_host.cpp` (with `queue_mutex`, clean resize/reset/unload lifecycle, and decoupled Vulkan headers so `t81` builds without `vita3k-libretro` cloned).
3. Port `src/txk_main.cpp` and `CMakeLists.txt` to build `txk` on macOS arm64 (POSIX `setenv`, `.dylib` loading, `txk_runtime` copying `vita3k_libretro.dylib` and `libMoltenVK.dylib`), evaluating `vita3k_memory_mapping=disabled` as the macOS default to avoid Apple Silicon 16 KB page-size write-protect trap spam, and assessing whether `vita3k_libretro` can suppress duplicate Objective-C SDL3 class warnings.

## Acceptance criteria

- [ ] `bash tools/build_vita3k.sh` builds a self-contained arm64 `vita3k_libretro.dylib` (only macOS system frameworks in `otool -L`) and makes pinned `libMoltenVK.dylib` available.
- [ ] `t81` and all existing `ctest` suites still build and pass when `third_party/vita3k-libretro` is absent.
- [ ] `src/lr_host.cpp` implements `RETRO_HW_CONTEXT_VULKAN` via direct `libMoltenVK.dylib` loading (no Khronos loader or Vulkan SDK required) with offscreen staging readback into `lr::Frame` and clean `Reset()` / `Unload()` teardown.
- [ ] `txk` compiles, links, and runs TxK (unpacked folder and `.pkg` + zRIF **PSN Package** path) on macOS arm64 at 1x and 2x internal resolution with working Vulkan/MoltenVK rendering (including Patch 5 point sprites), 48 kHz audio, **Prompt Patching**, PSN player name (`llama_vita_set_user_name`), windowed `SDL_Renderer` + settings menu (`--menu` / `--winshot`), and input/touch controls.
- [ ] Apple Silicon `vita3k_memory_mapping` behavior (16 KB page-size trap spam vs gameplay stability) and duplicate ObjC SDL3 class behavior in windowed mode are verified and resolved/documented.
```

---

### 4.3 Draft Follow-Up Ticket 2

**Title:** `Integrate TxK, MoltenVK, writable system/ path, and JIT entitlements into macOS launcher & .app bundle`  
**Labels:** `ready-for-agent`  
**Blocked by:** Follow-up Ticket 1, `#6`, `#8`

```markdown
## What to build

Wire the native macOS `txk` executable and its runtime libraries (`vita3k_libretro.dylib`, `libMoltenVK.dylib`) into the macOS launcher (#6) and `TempestCollection.app` packaging script (#8), ensuring clean `.app` bundle behavior and Apple Silicon JIT code-signing compatibility.

## Acceptance criteria

- [ ] The macOS build and packaging script (#8) builds and bundles `txk`, `vita3k_libretro.dylib`, and `libMoltenVK.dylib` into `TempestCollection.app` (with clean `@executable_path`/`@rpath` install names and zero copyrighted game files, firmware, or user saves).
- [ ] `txk` resolves its writable `system/vita3k/` directory (for unpacked core data, linked **Vita Firmware**, and shader/pipeline caches) outside the read-only `.app` bundle alongside `userdata/` (e.g. `~/Library/Application Support/TempestCollection/system`) while preserving portable `build/` runs.
- [ ] The macOS launcher (#6) detects TxK (unpacked title folders such as `PCSB00494`/`PCSE00397` and **PSN Package** `.pkg` + licence files) and launches `txk` cleanly with `--from-launcher`.
- [ ] Provide a `txk.entitlements` plist with `com.apple.security.cs.allow-jit` (and document `com.apple.security.cs.disable-library-validation` for ad-hoc hardened-runtime builds vs single-Team-ID Developer ID signing) and verify the bundled `txk` launches and runs under ad-hoc signing (and optionally `--options runtime`).
```
