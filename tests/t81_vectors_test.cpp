// t81_vectors_test.cpp - unit tests for Tempest 1981 Vector Renderer HUD classification, play hysteresis, and web bounds.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "t81_vectors.h"

namespace {

void Require(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "t81_vectors_test: FAILED: %s\n", what);
    std::exit(1);
  }
}

void PushLine(std::vector<float>& buf, float x0, float y0, float x1, float y1, float w = 1.f, float a = 0.8f,
              float r = 0.2f, float g = 0.4f, float b = 1.f) {
  buf.insert(buf.end(), {x0, y0, x1, y1, w, a, r, g, b});
}

void Feed(const std::vector<float>& buf) {
  t81_vectors::Frame f;
  f.lines = buf.data();
  f.count = int(buf.size() / 9);
  t81_vectors::NewFrame(f);
}

std::vector<float> MakePlayFrame(int frame_idx) {
  std::vector<float> buf;
  // Leading HUD run: 3 left HUD strokes + 2 right HUD strokes.
  PushLine(buf, 0.10f, 0.14f, 0.14f, 0.14f);
  PushLine(buf, 0.15f, 0.14f, 0.19f, 0.18f);
  PushLine(buf, 0.20f, 0.14f, 0.24f, 0.18f);
  PushLine(buf, 0.42f, 0.14f, 0.48f, 0.18f);
  PushLine(buf, 0.50f, 0.14f, 0.56f, 0.18f);

  // 32 static web lines spanning x 0.25..0.75, y 0.30..0.80.
  for (int i = 0; i < 16; ++i) {
    const float t = float(i) / 15.f;
    const float x = 0.25f + t * 0.50f;
    PushLine(buf, x, 0.30f, x, 0.80f);
    const float y = 0.30f + t * 0.50f;
    PushLine(buf, 0.25f, y, 0.75f, y);
  }

  // A moving trailing line inside kHudLeft after world lines: must NOT be classified as HUD
  // and must NOT expand the static web bounding box.
  const float dx = float(frame_idx % 7) * 0.01f;
  PushLine(buf, 0.10f + dx, 0.15f, 0.14f + dx, 0.15f);
  return buf;
}

std::vector<float> MakeAttractFrame(int frame_idx) {
  std::vector<float> buf = MakePlayFrame(frame_idx);
  // 30 short strokes below y = 0.90 (credits / copyright text -> attract mode).
  for (int i = 0; i < 30; ++i) {
    const float x = 0.10f + i * 0.02f;
    PushLine(buf, x, 0.92f, x + 0.01f, 0.93f);
  }
  return buf;
}

}  // namespace

int main() {
  t81_vectors::ResetState();

  // HUD leading-run classification and 10-frame play entry hysteresis.
  for (int i = 0; i < 9; ++i) {
    Feed(MakePlayFrame(i));
    const auto st = t81_vectors::State();
    Require(st.hud_left_count == 3 && st.hud_right_count == 2, "leading HUD run classification");
    Require(!st.play, "play stays false before 10 consecutive frames");
  }
  Feed(MakePlayFrame(9));
  {
    const auto st = t81_vectors::State();
    Require(st.play, "play becomes true on 10th consecutive frame");
    // Static web lines (seen for 10 frames) should update web bounds to [0.25-0.06, 0.30-0.06, 0.75+0.06, 0.80+0.06].
    Require(std::fabs(st.web_x0 - 0.19f) < 0.005f, "web_x0 updated from static lines");
    Require(std::fabs(st.web_y0 - 0.24f) < 0.005f, "web_y0 updated from static lines");
    Require(std::fabs(st.web_x1 - 0.81f) < 0.005f, "web_x1 updated from static lines");
    Require(std::fabs(st.web_y1 - 0.86f) < 0.005f, "web_y1 updated from static lines");
  }

  // Attract-mode frames require 30 consecutive frames to exit play (hysteresis).
  for (int i = 0; i < 29; ++i) {
    Feed(MakeAttractFrame(i));
    Require(t81_vectors::State().play, "play holds during brief attract/transition frames");
  }
  Feed(MakeAttractFrame(29));
  Require(!t81_vectors::State().play, "play exits after 30 non-play frames");

  std::fprintf(stderr, "t81_vectors_test: PASS\n");
  return 0;
}
