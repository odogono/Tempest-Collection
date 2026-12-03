#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "crt.h"
#include "gpu_shader.h"
#include "settings.h"
#include "t3k_native.h"

namespace {

constexpr int kSkipCode = 77;

void require(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "t3k_gpu_pipeline: FAILED: %s (SDL: %s)\n", what, SDL_GetError());
    std::exit(1);
  }
}

t3knative::Picture BuildSyntheticPicture() {
  t3knative::Picture pic;
  pic.flip = 1;

  // 1. Fill
  t3knative::Op fill;
  fill.kind = t3knative::Op::kFill;
  fill.x = 0;
  fill.y = 0;
  fill.w = 360;
  fill.h = 240;
  fill.colour = {0.1f, 0.5f, 0.5f, 1.0f};
  pic.ops.push_back(fill);

  // 2. Zoom feedback (exercises ycc_fade)
  t3knative::Op zoom;
  zoom.kind = t3knative::Op::kZoom;
  zoom.cx = 180;
  zoom.cy = 120;
  zoom.zx = 1.02f;
  zoom.zy = 1.02f;
  zoom.angle = 0.01f;
  zoom.fade = 0.9f;
  pic.ops.push_back(zoom);

  // 3. Ripple feedback (exercises ycc_ripple)
  t3knative::Op ripple;
  ripple.kind = t3knative::Op::kRipple;
  ripple.x = 0.0f;
  ripple.y = 0.01f;
  ripple.w = 0.0f;
  ripple.h = 0.01f;
  ripple.fade = 0.85f;
  ripple.colour = {0.5f, 0.5f, 0.5f, 1.0f};
  pic.ops.push_back(ripple);

  // 4. Plane with nearestZ (exercises ycc_plane_z)
  t3knative::Plane plane;
  plane.nearestZ = true;
  plane.cols = 1;
  plane.rows = 1;
  plane.mapping[0] = 0;
  plane.mapping[1] = 0;
  plane.mapping[2] = 360;
  plane.mapping[3] = 240;
  for (uint32_t& texel : plane.texture) texel = 0x808080FFu;
  plane.grid = {{0, 0, 0, 0}, {360, 0, 16, 0}, {0, 240, 0, 16}, {360, 240, 16, 16}};
  t3knative::Op planeOp;
  planeOp.kind = t3knative::Op::kPlane;
  planeOp.first = uint32_t(pic.planes.size());
  pic.planes.push_back(plane);
  pic.ops.push_back(planeOp);

  // 5. Web with gpuMapping (exercises ycc_web)
  t3knative::Web web;
  web.gpuMapping = true;
  for (uint32_t& texel : web.texture) texel = 0x908080FFu;
  web.quads = {{80, 60, 0, 0}, {280, 60, 16, 0}, {280, 180, 16, 16}, {80, 180, 0, 16}};
  t3knative::Op webOp;
  webOp.kind = t3knative::Op::kWeb;
  webOp.first = uint32_t(pic.webs.size());
  pic.webs.push_back(web);
  pic.ops.push_back(webOp);

  // 6. GPU ring and GPU number glyphs (exercises ycc_ring & ycc_number)
  t3knative::Glyph ring;
  ring.gpuRing = true;
  ring.x = 120;
  ring.y = 80;
  ring.w = 120;
  ring.h = 80;
  ring.ringParams[0] = 120;
  ring.ringParams[1] = 80;
  ring.ringParams[2] = 120;
  ring.ringParams[3] = 80;
  ring.ringParams[4] = 40;
  ring.ringParams[5] = 30;
  ring.ringParams[6] = 8;
  ring.ringParams[7] = 1.0f;
  ring.ringParams[12] = 180;
  ring.ringParams[13] = 120;
  for (uint32_t& texel : ring.ringTexture) texel = 0xA08080FFu;

  t3knative::Glyph num;
  num.gpuNumber = true;
  num.x = 140;
  num.y = 90;
  num.w = 32;
  num.h = 32;
  num.numberParams[0] = 140;
  num.numberParams[1] = 90;
  num.numberParams[2] = 32;
  num.numberParams[3] = 32;
  num.numberParams[4] = 1.0f;
  for (uint32_t& texel : num.numberTexture) texel = 0xB08080FFu;

  t3knative::Op textOp;
  textOp.kind = t3knative::Op::kText;
  textOp.first = uint32_t(pic.glyphs.size());
  textOp.count = 2;
  pic.glyphs.push_back(ring);
  pic.glyphs.push_back(num);
  pic.ops.push_back(textOp);

  // 7. Discs (exercises ycc_disc)
  t3knative::Blob blob;
  blob.x = 180;
  blob.y = 120;
  blob.r = 10;
  blob.colour = {0.9f, 0.5f, 0.5f, 0.8f};
  t3knative::Op blobOp;
  blobOp.kind = t3knative::Op::kBlobs;
  blobOp.first = uint32_t(pic.blobs.size());
  blobOp.count = 1;
  pic.blobs.push_back(blob);
  pic.ops.push_back(blobOp);

  // 8. Vector segments (exercises ycc_vector)
  t3knative::Seg seg{40, 40, 320, 200, {0.95f, 0.6f, 0.4f, 0.9f}, {0.85f, 0.4f, 0.6f, 0.9f}, 2.0f, true};
  t3knative::Op segOp;
  segOp.kind = t3knative::Op::kSegs;
  segOp.first = uint32_t(pic.segs.size());
  segOp.count = 1;
  pic.segs.push_back(seg);
  pic.ops.push_back(segOp);

  return pic;
}

}  // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "t3k_gpu_pipeline: skipping (no SDL video: %s)\n", SDL_GetError());
    return kSkipCode;
  }

  SDL_Window* win = SDL_CreateWindow("t3k_gpu_pipeline", 360, 240, SDL_WINDOW_HIDDEN);
  if (!win) {
    std::fprintf(stderr, "t3k_gpu_pipeline: skipping (no window: %s)\n", SDL_GetError());
    SDL_Quit();
    return kSkipCode;
  }

  SDL_Renderer* ren = t3knative::CreateRenderer(win);
  require(ren != nullptr, "t3knative::CreateRenderer returned null");

  SDL_GPUDevice* dev = SDL_GetGPURendererDevice(ren);
  const char* driver = SDL_GetCurrentVideoDriver();
  if (!dev && driver && (std::strcmp(driver, "dummy") == 0 || std::strcmp(driver, "offscreen") == 0)) {
    std::fprintf(stderr, "t3k_gpu_pipeline: skipping (headless video driver '%s')\n", driver);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return kSkipCode;
  }

  require(dev != nullptr, "SDL_GetGPURendererDevice returned null");
  require(std::strcmp(SDL_GetRendererName(ren), "gpu") == 0, "renderer is not SDL GPU backend");
  require(gpu_shader::SupportsShaders(dev), "GPU device does not support expected platform shader format");

  // Initialize all 11 YCrCb Pipeline shaders and all 6 CRT+/CRT++/Remaster shaders.
  // Note: t3k itself caps to CRT+ (0, 1); this test allows mode 2 to also verify CRT++ MSL shaders on Metal.
  require(t3knative::InitPipeline(ren), "t3knative::InitPipeline failed");
  crt::SetModeDefault(2, 2);
  require(crt::Init(ren), "crt::Init failed");
  require(crt::Available(), "crt::Available is false");
  require(crt::M7State() != nullptr, "crt::M7State is null");
  require(crt::ScarState() != nullptr, "crt::ScarState is null");

  {
    SDL_Texture* scene = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 360, 240);
    require(scene != nullptr, "create scene render target");
    SDL_Texture* output = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 360, 240);
    require(output != nullptr, "create output render target");
    SDL_SetRenderTarget(ren, scene);
    SDL_SetRenderDrawColor(ren, 32, 96, 192, 255);
    SDL_RenderClear(ren);
    SDL_SetRenderTarget(ren, nullptr);

    auto hasNonBlackPixels = [ren](SDL_Texture* target) -> bool {
      SDL_SetRenderTarget(ren, target);
      SDL_Surface* surf = SDL_RenderReadPixels(ren, nullptr);
      SDL_SetRenderTarget(ren, nullptr);
      if (!surf) return false;
      bool lit = false;
      for (int y = 0; y < surf->h && !lit; ++y) {
        for (int x = 0; x < surf->w; ++x) {
          uint8_t r = 0, g = 0, b = 0, a = 0;
          if (SDL_ReadSurfacePixel(surf, x, y, &r, &g, &b, &a) && (r > 0 || g > 0 || b > 0)) {
            lit = true;
            break;
          }
        }
      }
      SDL_DestroySurface(surf);
      return lit;
    };

    const SDL_FRect dst{0, 0, 360, 240};
    const t3knative::Picture pic = BuildSyntheticPicture();

    t3knative::Renderer nativeRen;
    nativeRen.Seed(ren, scene, dst);
    nativeRen.Draw(ren, pic, pic.segs, dst, 1.0f);

    // Exercise time-integrated temporal compositing (ycc_temporal)
    std::string err;
    require(nativeRen.DrawSimulationSample(ren, pic, dst, 0, 2, err, nullptr, 1,
                                           t3knative::FeedbackSampling::timeIntegrated),
            err.empty() ? "DrawSimulationSample substep 0 failed" : err.c_str());
    require(nativeRen.DrawSimulationSample(ren, pic, dst, 1, 2, err, nullptr, 1,
                                           t3knative::FeedbackSampling::timeIntegrated),
            err.empty() ? "DrawSimulationSample substep 1 failed" : err.c_str());

    // Exercise feedback capture & restore used by Native State save/load
    t3knative::FeedbackState fb;
    require(nativeRen.CaptureFeedback(ren, fb, err), err.empty() ? "CaptureFeedback failed" : err.c_str());
    require(fb.width > 0 && fb.height > 0 && !fb.pixels.empty(), "CaptureFeedback produced empty image");
    require(nativeRen.RestoreFeedback(ren, fb, err), err.empty() ? "RestoreFeedback failed" : err.c_str());

    // Exercise CRT+ (glow + crt) and verify non-black shader output
    settings::Set("crt", "1");
    crt::LoadSettings();
    require(crt::Mode() == 1, "expected CRT+ mode 1");
    SDL_SetRenderTarget(ren, output);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    crt::DrawPicture(ren, scene, dst, 360, 240);
    require(hasNonBlackPixels(output), "CRT+ DrawPicture produced black output");

    // Exercise CRT++ (psy_trail + psy_mix + glow + crt) and verify non-black shader output
    settings::Set("crt", "2");
    crt::LoadSettings();
    require(crt::Mode() == 2, "expected CRT++ mode 2");
    SDL_SetRenderTarget(ren, output);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    crt::DrawPicture(ren, scene, dst, 360, 240);
    require(hasNonBlackPixels(output), "CRT++ DrawPicture produced black output");

    // Exercise Remaster scar & m7 shaders and verify shader uniform + output behavior
    const float corners[4][2] = {{0, 0}, {360, 0}, {0, 240}, {360, 240}};
    const crt::Melt melt{0.01f, 0.006f, 0.25f, 1, 0.02f, 0.0f, 0.04f};
    SDL_SetRenderTarget(ren, output);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    crt::DrawScar(ren, scene, corners, 360, 240, 0.1f, &melt);
    require(hasNonBlackPixels(output), "Remaster DrawScar (dim=0.1) produced black output");
    SDL_SetRenderTarget(ren, output);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    crt::DrawScar(ren, scene, corners, 360, 240, 0.9f, &melt);
    require(!hasNonBlackPixels(output), "Remaster DrawScar (dim=0.9) should dim scene below threshold");

    SDL_SetRenderTarget(ren, output);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    require(SDL_SetGPURenderState(ren, crt::M7State()), "bind M7State");
    require(SDL_RenderTexture(ren, scene, nullptr, &dst), "draw with M7State");
    require(SDL_SetGPURenderState(ren, nullptr), "unbind M7State");
    require(hasNonBlackPixels(output), "Remaster M7State produced black output");

    SDL_SetRenderTarget(ren, nullptr);
    require(SDL_RenderPresent(ren), "SDL_RenderPresent failed");
    SDL_DestroyTexture(output);
    SDL_DestroyTexture(scene);
  }

  crt::Shutdown();
  t3knative::ShutdownPipeline();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();

  std::printf("t3k_gpu_pipeline: passed (%s shaders on SDL GPU renderer)\n", gpu_shader::kFormatName);
  return 0;
}
