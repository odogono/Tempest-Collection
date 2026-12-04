#include "menu.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

int g_fail = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_fail;
  }
}

void TestNavNormalMode() {
  bool keys[SDL_SCANCODE_COUNT]{};

  keys[SDL_SCANCODE_BACKSPACE] = true;
  menu::Nav n = menu::ReadNav(nullptr, keys);
  Expect(n.back, "Backspace sets nav.back");
  Expect(!n.reset, "Backspace does not set nav.reset");
  keys[SDL_SCANCODE_BACKSPACE] = false;

  keys[SDL_SCANCODE_DELETE] = true;
  n = menu::ReadNav(nullptr, keys);
  Expect(n.reset, "Forward Delete sets nav.reset");
  Expect(!n.back, "Forward Delete does not set nav.back");
  keys[SDL_SCANCODE_DELETE] = false;

  keys[SDL_SCANCODE_R] = true;
  n = menu::ReadNav(nullptr, keys);
#ifdef __APPLE__
  Expect(n.reset, "macOS: R sets nav.reset");
#else
  Expect(!n.reset, "non-macOS: R does not set nav.reset");
#endif
  Expect(!n.back, "R does not set nav.back");
  keys[SDL_SCANCODE_R] = false;

  keys[SDL_SCANCODE_ESCAPE] = true;
  n = menu::ReadNav(nullptr, keys);
  Expect(n.back && n.cancel && !n.reset, "Escape sets back+cancel, not reset");
  keys[SDL_SCANCODE_ESCAPE] = false;
}

void TestNavWhileTyping() {
  menu::Page p;
  p.Text("Name", "test_name", "AAA", 8, menu::kGameAction);
  menu::SetPage("TEST", std::move(p));
  menu::Open(false);
  // Release initial held-guard frame, then press ok to enter text edit mode.
  menu::Update(menu::Nav{}, 1000);
  menu::Nav press_ok;
  press_ok.ok = true;
  menu::Update(press_ok, 2000);

  bool keys[SDL_SCANCODE_COUNT]{};
  keys[SDL_SCANCODE_R] = true;
  keys[SDL_SCANCODE_DELETE] = true;
  keys[SDL_SCANCODE_BACKSPACE] = true;
  keys[SDL_SCANCODE_Z] = true;
  menu::Nav n = menu::ReadNav(nullptr, keys);
  Expect(!n.reset, "While typing: R and Delete do not set nav.reset");
  Expect(!n.back, "While typing: Backspace does not set nav.back");
  Expect(!n.ok, "While typing: Z does not set nav.ok");

  std::memset(keys, 0, sizeof keys);
  keys[SDL_SCANCODE_RETURN] = true;
  n = menu::ReadNav(nullptr, keys);
  Expect(n.ok, "While typing: Return still sets nav.ok");

  std::memset(keys, 0, sizeof keys);
  keys[SDL_SCANCODE_ESCAPE] = true;
  n = menu::ReadNav(nullptr, keys);
  Expect(n.back && n.cancel, "While typing: Escape still sets nav.back and nav.cancel");

  menu::Close();
}

void TestKeyboardHintsMode() {
#ifdef __APPLE__
  unsetenv("MENU_INPUT");
  menu::SetKeyboardHints(false);
  Expect(!menu::KeyboardHints(), "SetKeyboardHints(false) selects gamepad hints");

  bool keys[SDL_SCANCODE_COUNT]{};
  keys[SDL_SCANCODE_R] = true;
  (void)menu::ReadNav(nullptr, keys);
  Expect(menu::KeyboardHints(), "Keyboard nav press flips hints to keyboard");

  setenv("MENU_INPUT", "gamepad", 1);
  Expect(!menu::KeyboardHints(), "MENU_INPUT=gamepad forces gamepad hints");
  setenv("MENU_INPUT", "keyboard", 1);
  Expect(menu::KeyboardHints(), "MENU_INPUT=keyboard forces keyboard hints");
  unsetenv("MENU_INPUT");
#endif
}

}  // namespace

int main() {
  TestNavNormalMode();
  TestNavWhileTyping();
  TestKeyboardHintsMode();
  if (g_fail) {
    std::fprintf(stderr, "menu_input_test: %d failure(s)\n", g_fail);
    return 1;
  }
  std::printf("menu_input_test: ok\n");
  return 0;
}
