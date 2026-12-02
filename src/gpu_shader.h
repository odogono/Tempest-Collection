#pragma once

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>

#ifdef __APPLE__
#define GPU_SHADER_BYTES(name) k_##name##_msl, sizeof(k_##name##_msl)
#else
#define GPU_SHADER_BYTES(name) k_##name##_dxil, sizeof(k_##name##_dxil)
#endif

namespace gpu_shader {

#ifdef __APPLE__
inline constexpr SDL_GPUShaderFormat kFormat = SDL_GPU_SHADERFORMAT_MSL;
inline constexpr const char* kEntrypoint = "main0";
inline constexpr const char* kFormatName = "MSL";
inline constexpr const char* kRendererShaderProp = SDL_PROP_RENDERER_CREATE_GPU_SHADERS_MSL_BOOLEAN;
#else
inline constexpr SDL_GPUShaderFormat kFormat = SDL_GPU_SHADERFORMAT_DXIL;
inline constexpr const char* kEntrypoint = "main";
inline constexpr const char* kFormatName = "DXIL";
inline constexpr const char* kRendererShaderProp = SDL_PROP_RENDERER_CREATE_GPU_SHADERS_DXIL_BOOLEAN;
#endif

inline void EnableRendererShaders(SDL_PropertiesID props) {
  SDL_SetBooleanProperty(props, kRendererShaderProp, true);
}

inline bool SupportsShaders(SDL_GPUDevice* device) {
  return device && (SDL_GetGPUShaderFormats(device) & kFormat) != 0;
}

inline SDL_GPUShader* CreateFragmentShader(SDL_GPUDevice* device, const unsigned char* code, size_t size,
                                           uint32_t num_samplers, uint32_t num_uniform_buffers = 0) {
  SDL_GPUShaderCreateInfo info{};
  info.code = code;
  info.code_size = size;
  info.entrypoint = kEntrypoint;
  info.format = kFormat;
  info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  info.num_samplers = num_samplers;
  info.num_uniform_buffers = num_uniform_buffers;
  return SDL_CreateGPUShader(device, &info);
}

}  // namespace gpu_shader
