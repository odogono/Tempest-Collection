# Cross-compile HLSL shaders to committed MSL byte-array headers for macOS

Tempest Collection authors all 17 fragment shaders in HLSL (`src/shaders/*.frag.hlsl`), originally compiled to committed DXIL byte-array headers (`*.dxil.h`) via Windows SDK `dxc.exe` for SDL3's D3D12 GPU renderer. To support Metal on macOS without maintaining parallel shader sources or requiring shader compilers during normal builds, we extend `tools/build_shaders.py` to cross-compile the same HLSL sources through `glslc` (HLSL to SPIR-V) and `spirv-cross --msl --msl-decoration-binding --msl-version 10200` into committed hex byte-array headers (`src/shaders/<name>.msl.h`), validated against macOS's built-in Metal runtime (`MTLCreateSystemDefaultDevice().makeLibrary(source:)`), and selected at compile time via `#ifdef __APPLE__` in a shared `src/gpu_shader.h` helper.

Known-good generator versions for byte-for-byte reproduction of the committed `*.msl.h` headers are Homebrew `shaderc 2026.4` (`glslc`) and `spirv-cross 1.4.363.0`. Different `spirv-cross` versions (for example `vulkan-sdk-1.4.304.1`) still emit valid Metal shaders but can differ in generated MSL text (such as `ycc_web.msl.h`).

## Considered Options

- **`SDL_shadercross` CLI**: Used by SDL3's own internal shader script, but not packaged in Homebrew and adds a custom build dependency compared to standard `brew install shaderc spirv-cross`.
- **Hand-maintained MSL shaders**: Eliminates the cross-compilation step, but duplicates 17 shaders and risks visual drift between Windows and macOS.
- **Raw C++ string literals (`R"(...)"`) in `*.msl.h`**: Produces readable git diffs, but `crt.frag.hlsl` compiles to ~24 KB of MSL, exceeding MSVC's 16,380-byte C2026 string-literal limit, and requires stripping the trailing NUL byte for SDL3's `initWithBytes:length:encoding:NSUTF8StringEncoding`. Hex byte arrays (`static const unsigned char k_<name>_msl[]`) mirror `*.dxil.h` and SDL3's own `*.msl.h` headers with exact `sizeof()`.
- **Dual-embedded shaders with runtime format dispatch**: Includes both DXIL and MSL blobs in every binary and branches on `SDL_GetGPUShaderFormats`. Rejected because Metal is Apple-only and DXIL is Windows/Proton-only; compile-time `#ifdef __APPLE__` selection keeps each platform's binary free of unused shader blobs while still verifying device support at init time.
- **Requiring `xcrun metal` exclusively for validation**: Xcode installations without the optional `MetalToolchain` component fail `xcrun metal` with `missing Metal Toolchain`. Validating through macOS's built-in Metal runtime works out of the box and tests the exact `MTLLibrary` compilation path SDL3 uses at runtime, with `xcrun metal` kept as a fallback when no GPU device is present.

## Consequences

- `--msl-decoration-binding` is mandatory: without it, `spirv-cross` assigns Metal texture/sampler indices in SPIR-V encounter order and silently swaps `u_texture` (`t0`/`s0`) and `u_picture` (`t1`/`s1`) in `psy_mix.frag.hlsl`. The build script enforces HLSL `register(...)` to MSL `[[buffer]]`/`[[texture]]`/`[[sampler]]` parity on every run.
- Because `main` is reserved in MSL, `spirv-cross` emits entrypoint `"main0"` (matching SDL3's internal Metal shaders); `src/gpu_shader.h` supplies `"main0"` on `__APPLE__` and `"main"` elsewhere.
- Normal macOS builds only compile the committed `*.msl.h` headers and require neither `glslc` nor `spirv-cross`; developers only need those tools when editing `.frag.hlsl` sources.
