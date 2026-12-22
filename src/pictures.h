#pragma once
// The picture of each device: the one the user picked ("Change picture..."), else the outline of its
// EcoFlow model, else the usual Segoe Fluent symbol for its kind.
//
// A picture is named by a short id, stored per device key in the settings:
//   "art:delta"    an outline drawn by the app (device_art.h)
//   "glyph:E962"   a Segoe Fluent Icons symbol
//   "file:x.png"   the user's own picture, copied to %LOCALAPPDATA%\WirelessBattery\pictures
//   ""             the default symbol for the kind of device
// Everything here belongs to the UI thread.
#include <windows.h>

#include <string>
#include <vector>

#include "devices.h"

namespace pictures {

struct Image {
    int w = 0, h = 0;
    std::vector<BYTE> a;       // coverage / alpha
    std::vector<DWORD> color;  // premultiplied BGRA for the user's own pictures; empty = takes the text colour
};

// Reads the saved choices; call once at startup.
void Load();
// The picture to show for a device ("" = the default symbol).
std::wstring IdFor(const DeviceStatus& s);
bool HasChoice(const std::wstring& key);
void Reset(const std::wstring& key);

// The symbol of a "glyph:" id, else 0.
wchar_t GlyphOf(const std::wstring& id);
// An "art:" or "file:" picture that fits into size x size pixels; empty when it cannot be drawn. Cached.
const Image& Render(const std::wstring& id, int size);
// Draws any picture centred in `r`; `fallback` is the symbol used for "" and for missing files.
void Draw(HDC dc, const RECT& r, const std::wstring& id, wchar_t fallback, COLORREF color);

// The "Change picture" window. True when the choice changed (already saved).
bool Choose(HWND owner, const DeviceStatus& s, const std::wstring& name, wchar_t fallback);

}  // namespace pictures
