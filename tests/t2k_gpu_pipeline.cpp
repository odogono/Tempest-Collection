// t2k_gpu_pipeline.cpp - live Metal/SDL3 GPU smoke test for Tempest 2000's CRT++, scar, and M7 shaders.
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "crt.h"
#include "gpu_shader.h"
#include "settings.h"

namespace {

constexpr int kSkipCode = 77;

void Require(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "t2k_gpu_pipeline: FAILED: %s (SDL: %s)\n", what, SDL_GetError());
    std::exit(1);
  }
}

}  // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (no video device: %s)\n", SDL_GetError());
    return kSkipCode;
  }

  SDL_Window* win = SDL_CreateWindow("t2k_gpu_pipeline", 640, 480, SDL_WINDOW_HIDDEN);
  if (!win) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (no window: %s)\n", SDL_GetError());
    SDL_Quit();
    return kSkipCode;
  }

  SDL_Renderer* ren = crt::CreateRenderer(win);
  if (!ren) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (no renderer: %s)\n", SDL_GetError());
    SDL_DestroyWindow(win);
    SDL_Quit();
    return kSkipCode;
  }

  const char* driver = SDL_GetRendererName(ren);
  if (!driver || std::strcmp(driver, "gpu") != 0) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (renderer is '%s', not 'gpu')\n", driver ? driver : "(null)");
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return kSkipCode;
  }

  // Match t2k's defaults: CRT++ (mode 2) enabled by default.
  crt::SetModeDefault(2, 2);
  Require(crt::Init(ren), "crt::Init");
  Require(crt::Available(), "crt::Available");
  Require(crt::Mode() == 2, "t2k default CRT++ mode (2) active");
  Require(crt::ScarState() != nullptr, "scar shader state ready");
  Require(crt::M7State() != nullptr, "m7 shader state ready");

  SDL_Texture* scene = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 640, 480);
  SDL_Texture* fb_last = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 640, 480);
  SDL_Texture* m7_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 64, 64);
  Require(scene && fb_last && m7_tex, "create render target textures");

  // Seed fb_last and m7_tex with synthetic colours.
  SDL_SetRenderTarget(ren, fb_last);
  SDL_SetRenderDrawColor(ren, 30, 80, 180, 255);
  SDL_RenderClear(ren);
  SDL_SetRenderTarget(ren, m7_tex);
  SDL_SetRenderDrawColor(ren, 220, 160, 40, 255);
  SDL_RenderClear(ren);

  // Exercise Remaster scar melt and M7 shaders into scene.
  SDL_SetRenderTarget(ren, scene);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  const float corners[4][2] = {{0.f, 0.f}, {640.f, 0.f}, {0.f, 480.f}, {640.f, 480.f}};
  const crt::Melt melt{0.01f, 0.006f, 0.35f, 42u, 0.017f, 0.15f, 12.f / 240.f};
  crt::DrawScar(ren, fb_last, corners, 640, 480, 0.92f, &melt);

  SDL_SetGPURenderState(ren, crt::M7State());
  SDL_FRect m7_dst{160.f, 120.f, 320.f, 240.f};
  Require(SDL_RenderTexture(ren, m7_tex, nullptr, &m7_dst), "M7 shader draw");
  SDL_SetGPURenderState(ren, nullptr);

  // Exercise CRT++ (mode 2), CRT+ (mode 1), and off (mode 0) passes.
  SDL_SetRenderTarget(ren, nullptr);
  const SDL_FRect view{0.f, 0.f, 640.f, 480.f};
  for (int mode : {2, 2, 1, 0}) {
    settings::Set("crt", std::to_string(mode));
    crt::LoadSettings();
    Require(crt::Mode() == mode, "CRT mode switched cleanly");
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    crt::DrawPicture(ren, scene, view, 320.f, 240.f);
    Require(SDL_RenderPresent(ren), "SDL_RenderPresent");
  }

  SDL_DestroyTexture(m7_tex);
  SDL_DestroyTexture(fb_last);
  SDL_DestroyTexture(scene);
  crt::Shutdown();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();

  std::fprintf(stderr, "t2k_gpu_pipeline: passed (%s shaders: CRT++, CRT+, scar, m7 on SDL GPU renderer)\n",
               gpu_shader::kFormatName);
  return 0;
}
