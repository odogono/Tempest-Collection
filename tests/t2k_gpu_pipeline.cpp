// t2k_gpu_pipeline.cpp - live Metal/SDL3 GPU smoke test for Tempest 2000's CRT++, scar, and M7 shaders.
#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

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

bool IsHeadlessVideoDriver(const char* name) {
  return !name || std::strcmp(name, "dummy") == 0 || std::strcmp(name, "offscreen") == 0;
}

struct Readback {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  size_t lit = 0;
};

Readback CaptureOutput(SDL_Renderer* ren) {
  SDL_Surface* raw = SDL_RenderReadPixels(ren, nullptr);
  Require(raw != nullptr, "SDL_RenderReadPixels");
  SDL_Surface* surf = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(raw);
  Require(surf != nullptr, "SDL_ConvertSurface RGBA32");

  Readback out;
  out.w = surf->w;
  out.h = surf->h;
  out.rgba.resize(size_t(out.w) * out.h * 4u);
  const auto* src = static_cast<const uint8_t*>(surf->pixels);
  for (int y = 0; y < out.h; ++y) {
    const uint8_t* row = src + size_t(y) * size_t(surf->pitch);
    uint8_t* dst = out.rgba.data() + size_t(y) * size_t(out.w) * 4u;
    std::memcpy(dst, row, size_t(out.w) * 4u);
    for (int x = 0; x < out.w; ++x) {
      const uint8_t r = row[x * 4 + 0];
      const uint8_t g = row[x * 4 + 1];
      const uint8_t b = row[x * 4 + 2];
      if (r >= 24 || g >= 24 || b >= 24) ++out.lit;
    }
  }
  SDL_DestroySurface(surf);
  return out;
}

size_t CountDifferentPixels(const Readback& a, const Readback& b) {
  Require(a.w == b.w && a.h == b.h && a.rgba.size() == b.rgba.size(), "readback dimensions match");
  size_t diff = 0;
  for (size_t i = 0; i < a.rgba.size(); i += 4) {
    const int dr = std::abs(int(a.rgba[i + 0]) - int(b.rgba[i + 0]));
    const int dg = std::abs(int(a.rgba[i + 1]) - int(b.rgba[i + 1]));
    const int db = std::abs(int(a.rgba[i + 2]) - int(b.rgba[i + 2]));
    if (dr + dg + db >= 18) ++diff;
  }
  return diff;
}

}  // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (no video device: %s)\n", SDL_GetError());
    return kSkipCode;
  }

  const char* video_driver = SDL_GetCurrentVideoDriver();
  if (IsHeadlessVideoDriver(video_driver)) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (headless video driver '%s')\n",
                 video_driver ? video_driver : "(null)");
    SDL_Quit();
    return kSkipCode;
  }

  SDL_Window* win = SDL_CreateWindow("t2k_gpu_pipeline", 640, 480, SDL_WINDOW_HIDDEN);
  if (!win) {
    std::fprintf(stderr, "t2k_gpu_pipeline: skipping (no window: %s)\n", SDL_GetError());
    SDL_Quit();
    return kSkipCode;
  }

  // On a working desktop video driver, falling back away from SDL's GPU renderer is a real regression.
  SDL_Renderer* ren = crt::CreateRenderer(win);
  Require(ren != nullptr, "crt::CreateRenderer");
  const char* driver = SDL_GetRendererName(ren);
  Require(driver != nullptr && std::strcmp(driver, "gpu") == 0,
          "SDL GPU renderer required on desktop video driver (must not fall back)");
  SDL_GPUDevice* gpu = SDL_GetGPURendererDevice(ren);
  Require(gpu != nullptr, "SDL_GetGPURendererDevice");
#ifdef __APPLE__
  const char* gpu_driver = SDL_GetGPUDeviceDriver(gpu);
  Require(gpu_driver != nullptr && std::strcmp(gpu_driver, "metal") == 0,
          "SDL GPU device must be backed by Metal on macOS");
#endif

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

  // Seed fb_last with dark-blue background and bright stripes, and m7_tex with bright gold.
  SDL_SetRenderTarget(ren, fb_last);
  SDL_SetRenderDrawColor(ren, 20, 60, 180, 255);
  SDL_RenderClear(ren);
  SDL_SetRenderDrawColor(ren, 240, 80, 220, 255);
  SDL_FRect stripe{80.f, 60.f, 480.f, 40.f};
  SDL_RenderFillRect(ren, &stripe);

  SDL_SetRenderTarget(ren, m7_tex);
  SDL_SetRenderDrawColor(ren, 230, 180, 40, 255);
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

  // Render CRT++ twice so the ping-pong feedback trail buffers accumulate and sample a non-black prior frame,
  // then render CRT+ (mode 1) and plain blit (mode 0), reading back pixels before present to verify each pass.
  SDL_SetRenderTarget(ren, nullptr);
  const SDL_FRect view{0.f, 0.f, 640.f, 480.f};
  Readback shot_off, shot_crt1, shot_crt2;
  const int modes[] = {2, 2, 1, 0};
  for (int i = 0; i < 4; ++i) {
    const int mode = modes[i];
    settings::Set("crt", std::to_string(mode));
    crt::LoadSettings();
    Require(crt::Mode() == mode, "CRT mode switched cleanly");
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    crt::DrawPicture(ren, scene, view, 320.f, 240.f);
    if (i == 1) shot_crt2 = CaptureOutput(ren);
    else if (mode == 1) shot_crt1 = CaptureOutput(ren);
    else if (mode == 0) shot_off = CaptureOutput(ren);
    Require(SDL_RenderPresent(ren), "SDL_RenderPresent");
  }

  const size_t total_px = size_t(shot_off.w) * size_t(shot_off.h);
  Require(shot_off.lit > total_px / 10, "plain blit (mode 0) rendered non-black scene");
  Require(shot_crt1.lit > total_px / 10, "CRT+ (mode 1) rendered non-black output");
  Require(shot_crt2.lit > total_px / 10, "CRT++ (mode 2) rendered non-black output");

  const size_t diff_1_vs_0 = CountDifferentPixels(shot_crt1, shot_off);
  const size_t diff_2_vs_0 = CountDifferentPixels(shot_crt2, shot_off);
  const size_t diff_2_vs_1 = CountDifferentPixels(shot_crt2, shot_crt1);
  Require(diff_1_vs_0 > total_px / 20, "CRT+ (mode 1) output differs from plain blit (mode 0)");
  Require(diff_2_vs_0 > total_px / 20, "CRT++ (mode 2) output differs from plain blit (mode 0)");
  Require(diff_2_vs_1 > total_px / 50, "CRT++ (mode 2) output differs from CRT+ (mode 1)");

  SDL_DestroyTexture(m7_tex);
  SDL_DestroyTexture(fb_last);
  SDL_DestroyTexture(scene);
  crt::Shutdown();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();

  std::fprintf(stderr,
               "t2k_gpu_pipeline: passed (%s shaders: CRT++ lit=%zu, CRT+ lit=%zu, plain lit=%zu; "
               "diffs 1v0=%zu 2v0=%zu 2v1=%zu)\n",
               gpu_shader::kFormatName, shot_crt2.lit, shot_crt1.lit, shot_off.lit, diff_1_vs_0, diff_2_vs_0,
               diff_2_vs_1);
  return 0;
}
