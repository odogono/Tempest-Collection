// txk_menu.h - TxK's settings page and controls functions for the shared menu (menu.h, controls.h).
#pragma once
#include <cstdint>

#include "menu.h"

namespace txk_menu {

// TxK's own menu actions.
enum Action { kRestart = menu::kGameAction, kPlayerName };

// The high-score name (setting player_name) when none is set: none - TxK then stays off the (pretend) PSN and its
// boards say "last-logged", as before there was a name.
constexpr const char* kDefaultPlayerName = "";

// The Vita's buttons, as controls:: functions (index 0 = none).
enum VitaFn { kNone, kCross, kCircle, kSquare, kTriangle, kL, kR, kStart, kSelect, kFnCount };

// Registers the controls functions (the Vita's buttons) and the menu page.
// from_launcher: the last item says "Return to launcher".
void Install(bool from_launcher);

// The RetroPad button bits (1 << vita::Btn) of the functions held in `held` (controls::Held).
uint16_t VitaButtons(uint32_t held);

// The pad button (controls:: order a b x y lb rb lt rt start ls rs) the Vita button `fn` is on, the first if several;
// -1 if none.
int PadButtonFor(int fn);

}  // namespace txk_menu
