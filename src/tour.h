#pragma once
// A short tour of the app: opened once on the very first start, and any time from the menu.
#include <windows.h>

namespace tour {

// True once per user: on the first start ever. Someone who already used the app before the tour existed is
// not interrupted. Call before anything else writes settings.
bool FirstStart();

// Opens the tour, or brings it to the front. "Add EcoFlow station..." posts `ecoflowMsg` to `owner`.
void Show(HWND owner, UINT ecoflowMsg);
HWND Window();  // null while closed

// Lets Tab / Enter / Esc work inside the window; call from the message loop before TranslateMessage.
bool PreTranslate(MSG* msg);

}  // namespace tour
