// t81_gpu_pipeline.cpp - live Metal/SDL3 GPU smoke test for Tempest 1981 Vector Renderer + CRT+/CRT++ pipeline.
#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "crt.h"
#include "settings.h"
#include "t81_vectors.h"

namespace {

constexpr int kSkipCode = 77;

void Require(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "t81_gpu_pipeline: FAILED: %s (SDL: %s)\n", what, SDL_GetError());
    std::exit(1);
  }
}

bool IsHeadlessVideoDriver(const char* name) {
  return !name || std::strcmp(name, "dummy") == 0 || std::strcmp(name, "offscreen") == 0;
}

struct Readback {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  size_t lit = 0;
};

Readback Capture(SDL_Renderer* ren) {
  SDL_Surface* sf = SDL_RenderReadPixels(ren, nullptr);
  Require(sf != nullptr, "SDL_RenderReadPixels");
  SDL_Surface* rgba = SDL_ConvertSurface(sf, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(sf);
  Require(rgba != nullptr, "SDL_ConvertSurface RGBA32");
  Readback out;
  out.w = rgba->w;
  out.h = rgba->h;
  out.rgba.resize(size_t(out.w) * size_t(out.h) * 4);
  for (int y = 0; y < out.h; ++y) {
    const uint8_t* src = static_cast<const uint8_t*>(rgba->pixels) + size_t(y) * size_t(rgba->pitch);
    uint8_t* dst = out.rgba.data() + size_t(y) * size_t(out.w) * 4;
    std::memcpy(dst, src, size_t(out.w) * 4);
    for (int x = 0; x < out.w; ++x) {
      const uint8_t* p = dst + size_t(x) * 4;
      if (p[0] > 16 || p[1] > 16 || p[2] > 16) ++out.lit;
    }
  }
  SDL_DestroySurface(rgba);
  return out;
}

size_t DiffPixels(const Readback& a, const Readback& b) {
  if (a.w != b.w || a.h != b.h) return size_t(-1);
  size_t diff = 0;
  for (size_t i = 0; i + 3 < a.rgba.size(); i += 4) {
    if (std::abs(int(a.rgba[i]) - int(b.rgba[i])) > 4 ||
        std::abs(int(a.rgba[i + 1]) - int(b.rgba[i + 1])) > 4 ||
        std::abs(int(a.rgba[i + 2]) - int(b.rgba[i + 2])) > 4) {
      ++diff;
    }
  }
  return diff;
}

std::vector<float> MakeTempestWebLines() {
  std::vector<float> buf;
  auto push = [&](float x0, float y0, float x1, float y1, float r, float g, float b, float a = 0.85f) {
    buf.insert(buf.end(), {x0, y0, x1, y1, 1.5f, a, r, g, b});
  };
  // HUD strokes.
  push(0.10f, 0.14f, 0.22f, 0.14f, 0.2f, 0.9f, 1.0f);
  push(0.45f, 0.14f, 0.58f, 0.14f, 1.0f, 0.9f, 0.2f);
  // Circular Tempest web (outer rim, inner ring, and 16 lanes).
  const float cx = 0.5f, cy = 0.55f;
  for (int i = 0; i < 16; ++i) {
    const float a0 = float(i) * 6.2831853f / 16.f;
    const float a1 = float(i + 1) * 6.2831853f / 16.f;
    const float ox0 = cx + std::cos(a0) * 0.28f, oy0 = cy + std::sin(a0) * 0.28f;
    const float ox1 = cx + std::cos(a1) * 0.28f, oy1 = cy + std::sin(a1) * 0.28f;
    const float ix0 = cx + std::cos(a0) * 0.08f, iy0 = cy + std::sin(a0) * 0.08f;
    const float ix1 = cx + std::cos(a1) * 0.08f, iy1 = cy + std::sin(a1) * 0.08f;
    push(ox0, oy0, ox1, oy1, 0.15f, 0.45f, 1.0f);
    push(ix0, iy0, ix1, iy1, 0.15f, 0.45f, 1.0f);
    push(ox0, oy0, ix0, iy0, 0.2f, 0.55f, 1.0f);
  }
  // Yellow player claw on lane 0.
  push(cx + 0.26f, cy - 0.03f, cx + 0.30f, cy, 1.0f, 0.95f, 0.1f, 1.0f);
  push(cx + 0.30f, cy, cx + 0.26f, cy + 0.03f, 1.0f, 0.95f, 0.1f, 1.0f);
  return buf;
}

}  // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "t81_gpu_pipeline: SKIP (SDL_Init failed: %s)\n", SDL_GetError());
    return kSkipCode;
  }
  const char* drv = SDL_GetCurrentVideoDriver();
  if (IsHeadlessVideoDriver(drv)) {
    std::fprintf(stderr, "t81_gpu_pipeline: SKIP (headless video driver %s)\n", drv ? drv : "null");
    SDL_Quit();
    return kSkipCode;
  }

  SDL_Window* win = SDL_CreateWindow("t81_gpu_pipeline", 640, 480, SDL_WINDOW_HIDDEN);
  if (!win) {
    std::fprintf(stderr, "t81_gpu_pipeline: SKIP (window creation failed: %s)\n", SDL_GetError());
    SDL_Quit();
    return kSkipCode;
  }

  // On a working desktop video driver, falling back away from SDL's GPU renderer or failing CRT init is a regression.
  SDL_Renderer* ren = crt::CreateRenderer(win);
  Require(ren != nullptr, "crt::CreateRenderer");
  const char* renderer_name = SDL_GetRendererName(ren);
  Require(renderer_name != nullptr && std::strcmp(renderer_name, "gpu") == 0,
          "SDL GPU renderer required on desktop video driver (must not fall back)");
  SDL_GPUDevice* gpu = SDL_GetGPURendererDevice(ren);
  Require(gpu != nullptr, "SDL_GetGPURendererDevice");
#ifdef __APPLE__
  const char* gpu_driver = SDL_GetGPUDeviceDriver(gpu);
  Require(gpu_driver != nullptr && std::strcmp(gpu_driver, "metal") == 0,
          "SDL GPU device must be backed by Metal on macOS");
#endif
  crt::SetModeDefault(0, 2);
  Require(crt::Init(ren), "crt::Init");
  Require(crt::Available(), "crt::Available");

  int ww = 0, wh = 0;
  SDL_GetRenderOutputSize(ren, &ww, &wh);
  Require(ww > 0 && wh > 0, "positive render output size");
  SDL_Texture* scene = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, ww, wh);
  Require(scene != nullptr, "create crt_scene target texture");
  SDL_SetTextureScaleMode(scene, SDL_SCALEMODE_LINEAR);

  t81_vectors::ResetState();
  const auto lines = MakeTempestWebLines();
  t81_vectors::Frame vf{lines.data(), int(lines.size() / 9)};
  for (int i = 0; i < 12; ++i) t81_vectors::NewFrame(vf);

  // 1) Direct Vector Renderer (verifies Metal MAXIMUM core + ADD glow blend modes).
  settings::Set("framing", "wide");
  settings::Set("aspect", "round");
  SDL_SetRenderTarget(ren, nullptr);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  t81_vectors::Draw(ren, ww, wh, 0.5f);
  const Readback raw = Capture(ren);
  SDL_RenderPresent(ren);
  Require(raw.lit > 500, "direct Vector Renderer produced lit pixels");

  // 2) Vector Renderer -> CRT+ (mode 1) and CRT++ (mode 2).
  auto render_crt = [&](int mode) {
    settings::Set("crt", std::to_string(mode));
    crt::LoadSettings();
    Readback last;
    for (int f = 0; f < 3; ++f) {
      SDL_SetRenderTarget(ren, scene);
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
      SDL_RenderClear(ren);
      t81_vectors::Draw(ren, ww, wh, 1.f / 60.f);
      SDL_SetRenderTarget(ren, nullptr);
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
      SDL_RenderClear(ren);
      crt::DrawPicture(ren, scene, SDL_FRect{0, 0, float(ww), float(wh)}, 480.f * float(ww) / float(wh), 480.f);
      if (f == 2) last = Capture(ren);
      SDL_RenderPresent(ren);
    }
    return last;
  };

  const Readback crt_plus = render_crt(1);
  const Readback crt_plus_plus = render_crt(2);
  Require(crt_plus.lit > 500, "CRT+ pass produced lit pixels");
  Require(crt_plus_plus.lit > 500, "CRT++ pass produced lit pixels");
  Require(DiffPixels(crt_plus, crt_plus_plus) > 100, "CRT++ differs from CRT+ on Metal");

  t81_vectors::Shutdown();
  SDL_DestroyTexture(scene);
  crt::Shutdown();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  std::fprintf(stderr, "t81_gpu_pipeline: PASS (raw=%zu crt+=%zu crt++=%zu lit px)\n", raw.lit, crt_plus.lit,
               crt_plus_plus.lit);
  return 0;
}
