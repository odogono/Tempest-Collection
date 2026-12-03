# Use offscreen Vulkan via direct MoltenVK and staging readback for TxK on macOS

On Windows, `src/lr_host.cpp` drives the patched Vita3K libretro core (`txk`) with a hidden OpenGL 4.4 Core context and `glReadPixels` into `lr::Frame` (`XRGB8888`), which `src/txk_main.cpp` uploads to an `SDL_Renderer` texture. Because macOS caps OpenGL at 4.1, upstream `WizzardSK/vita3k-libretro` disables OpenGL on `__APPLE__` and requires `RETRO_HW_CONTEXT_VULKAN`. On macOS arm64, `lr_host` will load `libMoltenVK.dylib` directly via `SDL_LoadObject`, negotiate an offscreen Vulkan 1.1 device (`surface = VK_NULL_HANDLE`) through Vita3K's `retro_hw_render_context_negotiation_interface_vulkan::create_device` callback, and copy each presented `VkImage` (`set_image`) through a host-visible staging buffer into `lr::Frame`.

## Considered Options

- **Bundled Khronos Vulkan loader (`libvulkan.1.dylib`) + `MoltenVK_icd.json` + `libMoltenVK.dylib`**: Standard desktop Vulkan setup, but adds an extra dylib and ICD manifest path resolution (`VK_ICD_FILENAMES`) inside `TempestCollection.app`. Vita3K's libretro Vulkan path never links `libvulkan`—it dispatches exclusively through the `PFN_vkGetInstanceProcAddr` supplied by the frontend—and MoltenVK v1.4.1 exports `vkGetInstanceProcAddr` directly. Loading `libMoltenVK.dylib` directly eliminates the loader and ICD manifest completely.
- **Require users to install the LunarG Vulkan SDK or Homebrew `molten-vk`**: Simpler build packaging, but breaks the self-contained `.app` bundle goal (Issue #8) and shifts native dependency setup onto end users.
- **Zero-copy Vulkan/MoltenVK → Metal presentation (`vkGetMTLTextureMVK` or Vulkan swapchain)**: Avoids the staging-buffer copy, but forces `txk_main.cpp` off `SDL_Renderer` and `lr::Frame`, breaks or duplicates `--headless` / `--shot` capture, and couples Vita3K's render queue to window presentation. On Apple Silicon unified memory, synchronous staging readback sustains full 60 fps even at 2x internal resolution (`1920×1088`), so zero-copy interop is deferred unless profiling later shows a bottleneck at 3x–4x.

## Consequences

- `TempestCollection.app` (and local `build/`) only need to ship `libMoltenVK.dylib` alongside `vita3k_libretro.dylib`—no Khronos Vulkan loader, no `MoltenVK_icd.json`, and no end-user Vulkan SDK install.
- Because Vita3K's `required_device_extensions` includes `VK_KHR_swapchain` even when `surface == VK_NULL_HANDLE`, `lr_host` must enable `VK_KHR_surface` and `VK_KHR_portability_enumeration` (with `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`) on the `VkInstance` and pass `VK_KHR_portability_subset` into `create_device`'s `required_device_extensions`.
- `lr_host` must guard all Vulkan queue submissions with a mutex exposed through `retro_hw_render_interface_vulkan::lock_queue` / `unlock_queue`, since Vita3K submits work from its own render thread concurrently with `retro_run`.
- `txk_main.cpp` keeps its existing `SDL_Renderer` window, settings menu, and `--headless` / `--shot` / `--winshot` workflows unchanged across Windows and macOS.
