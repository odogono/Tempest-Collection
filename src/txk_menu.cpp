// txk_menu.cpp - see txk_menu.h.
#include "txk_menu.h"

#include "controls.h"
#include "pads.h"
#include "settings.h"
#include "lr_host.h"

namespace txk_menu {
namespace {

// The RetroPad button each controls:: function (VitaFn) presses (the core maps RetroPad B to Cross, A to Circle, Y to
// Square, X to Triangle).
const int kBit[kFnCount] = {-1, lr::B, lr::A, lr::Y, lr::X, lr::L, lr::R, lr::START, lr::SELECT};

}  // namespace

void Install(bool from_launcher) {
  // Xbox layout by position: A = Cross, B = Circle, X = Square, Y = Triangle, Start = Start. Back opens this menu, so
  // Select (TxK: options on the title, mode change on level select, quit from pause) moves to LB, as Tempest 4000 has
  // its quit there - and the game's prompts are rewritten to say LB (txk_main.cpp PatchPrompts). L (hold the claw and
  // wiggle it) and R (jump) go to the triggers: LT / RT.
  //                                             a       b        x        y          lb       rb     lt  rt  start   ls     rs
  const int defaults[controls::kButtonCount] = {kCross, kCircle, kSquare, kTriangle, kSelect, kNone, kL, kR, kStart, kNone, kNone};
  controls::Setup({{"cross", "Cross"}, {"circle", "Circle"}, {"square", "Square"}, {"triangle", "Triangle"},
                   {"l", "L"}, {"r", "R"}, {"start", "Start"}, {"select", "Select"}},
                  defaults);
  controls::SetupKeys({"Z", "X", "A", "S", "Q", "W", "Return", "Tab"});   // (the fixed keys before they could be bound)

  menu::SetAccent(80 / 255.f, 200 / 255.f, 1.f);   // the launcher's colour for this game (launcher_view.cpp kStyles)
  menu::Page p;
  p.Button("Resume", menu::kClose, true);
  p.Header("GAME");
  p.Choice("Volume", "volume", {"0", "0.25", "0.5", "0.75", "1", "1.25", "1.5"},
           {"Off", "25%", "50%", "75%", "100%", "125%", "150%"})->def_value = "1";
  p.Button("Restart the game", kRestart, true);
  // TxK's high scores carry the account's name (it asks for the PSN ID; txk_main.cpp SetPlayerName, SyncBoards).
  p.Text("Player name (high scores)", "player_name", kDefaultPlayerName, 16, kPlayerName);
  p.Header("CONTROLS");
  p.Choice("Controller", "controller", {"auto"}, {"Any (last used)"})->refresh = pads::FillChoice;
  // The game's button prompts name the pad buttons the Vita's are on (txk_main.cpp PatchPrompts): Xbox names, or
  // PlayStation ones (the Cross / Circle / Square / Triangle symbols, L1 / R1 / L2 / R2).
  p.Choice("Button prompts", "button_prompts", {"xbox", "playstation"}, {"Xbox (A B LB LT)", "PlayStation (Cross L1 L2)"});
  p.Binds();
  p.Header("PICTURE");
  p.Button("Fullscreen", menu::kToggleFullscreen);
  p.Choice("Internal resolution (restart the game to apply)", "vita3k_resolution_multiplier", {"1", "2", "3", "4"},
           {"1x 960x544", "2x 1920x1088", "3x 2880x1632", "4x 3840x2176"});
  p.Choice("Texture filtering (anisotropic)", "vita3k_anisotropic_filtering", {"1", "2", "4", "8", "16"},
           {"Off", "2x", "4x", "8x", "16x"});
  p.Choice("Picture scaling", "picture_filter", {"smooth", "sharp"}, {"Smooth (bilinear)", "Sharp pixels"});
  p.Header("");
  p.ResetAll();
  p.Button(from_launcher ? "Return to launcher" : "Quit", menu::kQuit, true);
  menu::SetPage("TxK - SETTINGS", std::move(p));
}

uint16_t VitaButtons(uint32_t held) {
  uint16_t b = 0;
  for (int f = kCross; f < kFnCount; ++f)
    if (controls::FnHeld(held, f)) b |= uint16_t(1u << kBit[f]);
  return b;
}

int PadButtonFor(int fn) {
  for (int b = 0; b < controls::kButtonCount; ++b)
    if (controls::FnOf(b) == fn) return b;
  return -1;
}

}  // namespace txk_menu
