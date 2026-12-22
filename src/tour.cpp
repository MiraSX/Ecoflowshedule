#include "tour.h"

#include <algorithm>
#include <string>

#include "i18n.h"
#include "memory_trim.h"
#include "pictures.h"

namespace tour {
namespace {

const wchar_t kSettingsKey[] = L"Software\\WirelessBattery";
const wchar_t kShownValue[] = L"TourShown";
const wchar_t kWindowClass[] = L"WirelessBatteryTour";

enum : int { IDC_BACK = 100, IDC_ECOFLOW };
constexpr int kWidth = 620, kHeight = 500, kPicture = 220;  // client size and the drawing at the top

struct Page { const wchar_t *title, *text; };
const Page kPages[] = {
    { L"Welcome to BatteryHub",
      L"The battery level of your wireless mouse, headset, keyboard, gamepad and EcoFlow power station, always in view on the taskbar. Devices appear on their own as soon as they are switched on.\n\nThis short tour shows the main features." },
    { L"Point and click",
      L"Rest the mouse on a device to see its card: the level, whether it is charging, the estimated time left and a chart of the last 24 hours.\n\nClick a device to open its battery history." },
    { L"Everything else is in the menu",
      L"Right-click the devices on the taskbar (or the icon in the tray) to open the menu. Each device has its own submenu: hide it, move it, rename it, change its picture or choose when to be warned about a low battery." },
    { L"EcoFlow stations",
      L"Add a station with the e-mail and password of your EcoFlow account and the serial number of the station. You can add any number of stations: the account is filled in for the next one.\n\nLater: menu, EcoFlow stations." },
    { L"Make it yours",
      L"Menu, Display settings: four styles for the taskbar or plain tray icons, brand colors, and the place on the taskbar.\n\nThe menu also has the language, how often to check the batteries and Start with Windows." },
    { L"Your data stays with you",
      L"BatteryHub has no account, no ads and no usage statistics. Settings and battery history stay on this computer.\n\nThe app only contacts GitHub to look for updates (can be turned off in the menu) and, if you add a station, the EcoFlow servers." },
};
constexpr int kPageCount = (int)ARRAYSIZE(kPages);

HWND g_wnd = nullptr, g_owner = nullptr;
UINT g_ecoflowMsg = 0;
int g_page = 0;
bool g_light = true;
HFONT g_title = nullptr, g_text = nullptr, g_small = nullptr;

struct Palette { COLORREF bg, panel, bar, card, border, text, muted, accent, green, red, blue; };
constexpr Palette kDark = { RGB(32, 32, 32), RGB(24, 38, 58), RGB(20, 22, 28), RGB(44, 46, 52), RGB(70, 74, 84), RGB(242, 242, 242),
                            RGB(176, 180, 188), RGB(80, 160, 255), RGB(60, 200, 130), RGB(255, 100, 100), RGB(96, 205, 255) };
constexpr Palette kLight = { RGB(255, 255, 255), RGB(222, 234, 250), RGB(243, 243, 243), RGB(255, 255, 255), RGB(206, 212, 222), RGB(28, 28, 28),
                             RGB(96, 100, 108), RGB(0, 103, 192), RGB(18, 145, 68), RGB(200, 40, 40), RGB(0, 120, 212) };
const Palette& P() { return g_light ? kLight : kDark; }

int S(int v) { return MulDiv(v, g_wnd ? (int)GetDpiForWindow(g_wnd) : 96, 96); }

HFONT MakeFont(int px, int weight) {
    return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH, L"Segoe UI");
}

// ---- drawing: every coordinate is in 96-dpi pixels ------------------------------------------------

RECT Box(int x, int y, int w, int h) { return { S(x), S(y), S(x + w), S(y + h) }; }

void Round(HDC dc, int x, int y, int w, int h, int radius, COLORREF fill, COLORREF line) {
    HGDIOBJ brush = SelectObject(dc, CreateSolidBrush(fill)), pen = SelectObject(dc, CreatePen(PS_SOLID, 1, line));
    RECT r = Box(x, y, w, h);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(radius), S(radius));
    DeleteObject(SelectObject(dc, brush));
    DeleteObject(SelectObject(dc, pen));
}

void Write(HDC dc, HFONT font, const std::wstring& s, RECT r, COLORREF color, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

void Picture(HDC dc, int x, int y, int size, const wchar_t* id, COLORREF color) { pictures::Draw(dc, Box(x, y, size, size), id, 0xE772, color); }

struct Sample { const wchar_t* picture; int percent; bool charging; };
const Sample kSamples[] = { { L"glyph:E962", 82, false }, { L"glyph:E7F6", 45, true }, { L"glyph:E7FC", 15, false }, { L"art:stream", 96, false } };

COLORREF LevelColor(const Sample& s) { return s.charging ? P().blue : s.percent <= 20 ? P().red : P().text; }

// "[icon] 82%" with the level bar, as on the taskbar.
void Device(HDC dc, int x, int y, const Sample& s) {
    Picture(dc, x, y, 20, s.picture, P().text);
    Write(dc, g_text, std::to_wstring(s.percent) + L"%", Box(x + 25, y - 3, 44, 20), s.percent <= 20 ? P().red : P().text);
    Round(dc, x + 25, y + 18, 34, 3, 2, P().border, P().border);
    Round(dc, x + 25, y + 18, std::max(4, 34 * s.percent / 100), 3, 2, LevelColor(s), LevelColor(s));
    if (s.charging) Picture(dc, x + 60, y + 1, 13, L"glyph:E945", P().blue);
}

void Taskbar(HDC dc, int y) {
    Round(dc, -4, y, kWidth + 8, 48, 1, P().bar, P().border);
    for (int i = 0; i < 4; i++) Round(dc, 24 + i * 34, y + 14, 20, 20, 5, i ? P().border : P().accent, i ? P().border : P().accent);
    for (int i = 0; i < 4; i++) Device(dc, 208 + i * 80, y + 13, kSamples[i]);
    Write(dc, g_small, L"14:25", Box(556, y + 6, 50, 18), P().text);
    Write(dc, g_small, L"22.12", Box(556, y + 23, 50, 18), P().text);
}

void Cursor(HDC dc, int x, int y) {
    const POINT shape[] = { { 0, 0 }, { 0, 17 }, { 4, 13 }, { 7, 20 }, { 10, 19 }, { 7, 12 }, { 12, 12 } };
    POINT p[ARRAYSIZE(shape)];
    for (size_t i = 0; i < ARRAYSIZE(shape); i++) p[i] = { S(x + shape[i].x), S(y + shape[i].y) };
    HGDIOBJ brush = SelectObject(dc, GetStockObject(WHITE_BRUSH)), pen = SelectObject(dc, GetStockObject(BLACK_PEN));
    Polygon(dc, p, ARRAYSIZE(shape));
    SelectObject(dc, brush);
    SelectObject(dc, pen);
}

void DrawCard(HDC dc) {
    Taskbar(dc, 172);
    Round(dc, 216, 14, 220, 146, 12, P().card, P().border);
    Picture(dc, 232, 26, 20, L"glyph:E7F6", P().text);
    Write(dc, g_text, L"Cloud III Wireless", Box(260, 25, 170, 22), P().text);
    Write(dc, g_title, L"45%", Box(232, 48, 90, 30), P().text);
    Write(dc, g_small, T(L"charging"), Box(306, 53, 124, 22), P().blue);
    Round(dc, 232, 82, 188, 5, 4, P().border, P().border);
    Round(dc, 232, 82, 85, 5, 4, P().blue, P().blue);
    const int level[] = { 40, 37, 34, 30, 25, 21, 16, 12, 9, 14, 21, 28 };
    HGDIOBJ pen = SelectObject(dc, CreatePen(PS_SOLID, S(2), P().blue));
    for (int i = 0; i < 12; i++) {
        const int x = S(234 + i * 17), y = S(148 - level[i]);
        if (i) LineTo(dc, x, y);
        else MoveToEx(dc, x, y, nullptr);
    }
    DeleteObject(SelectObject(dc, pen));
    Cursor(dc, 304, 196);
}

void DrawMenu(HDC dc) {
    Round(dc, 60, 24, 230, 172, 10, P().card, P().border);
    Round(dc, 65, 30, 220, 30, 6, P().panel, P().panel);
    const wchar_t* names[] = { L"PRO X Superlight  ·  82%", L"Cloud III Wireless  ·  45%", L"Xbox Controller  ·  15%", L"STREAM Pro  ·  96%" };
    for (int i = 0; i < 4; i++) {
        Picture(dc, 74, 36 + i * 32, 18, kSamples[i].picture, P().text);
        Write(dc, g_small, names[i], Box(102, 30 + i * 32, 160, 30), P().text);
        Write(dc, g_small, L"\u203A", Box(268, 29 + i * 32, 12, 30), P().muted);
    }
    Write(dc, g_small, T(L"Display settings"), Box(102, 160, 176, 28), P().muted);
    Round(dc, 296, 24, 264, 172, 10, P().card, P().border);
    const struct { const wchar_t *icon, *text; } rows[] = {
        { L"glyph:E73E", L"Show on the taskbar" }, { L"glyph:E8AC", L"Rename device..." }, { L"glyph:E8B9", L"Change picture..." },
        { L"glyph:EA8F", L"Battery alerts" }, { L"glyph:E81C", L"Battery history..." } };
    for (int i = 0; i < 5; i++) {
        Picture(dc, 310, 37 + i * 32, 16, rows[i].icon, P().text);
        Write(dc, g_small, T(rows[i].text), Box(338, 30 + i * 32, 214, 30), P().text);
    }
    Cursor(dc, 250, 44);
}

void DrawStations(HDC dc) {
    const struct { const wchar_t *id, *name; int percent; } stations[] = {
        { L"art:riverpro", L"RIVER 2 Pro", 64 }, { L"art:delta", L"DELTA 2", 82 }, { L"art:deltapro", L"DELTA Pro", 38 }, { L"art:stream", L"STREAM", 96 } };
    for (int i = 0; i < 4; i++) {
        const int x = 32 + i * 142;
        Round(dc, x, 26, 130, 168, 12, P().card, P().border);
        Picture(dc, x + 27, 38, 76, stations[i].id, P().text);
        Write(dc, g_text, stations[i].name, Box(x, 120, 130, 22), P().text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        Write(dc, g_small, std::to_wstring(stations[i].percent) + L"%", Box(x, 142, 130, 20), P().muted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        Round(dc, x + 20, 170, 90, 6, 5, P().border, P().border);
        Round(dc, x + 20, 170, 90 * stations[i].percent / 100, 6, 5, P().green, P().green);
    }
}

void DrawStyles(HDC dc) {
    const wchar_t* names[] = { L"Icon", L"Icon (compact, percentage)", L"Icon (compact, bar)", L"Ring" };
    for (int i = 0; i < 4; i++) {
        const int x = 32 + i * 142;
        Round(dc, x, 40, 130, 140, 12, P().card, P().border);
        Write(dc, g_small, T(names[i]), Box(x + 6, 122, 118, 50), P().muted, DT_CENTER | DT_WORDBREAK);
        if (i == 0) Device(dc, x + 34, 74, kSamples[0]);
        if (i == 1 || i == 2) Picture(dc, x + 53, 60, 24, L"glyph:E962", P().text);
        if (i == 1) Write(dc, g_text, L"82%", Box(x, 86, 130, 20), P().text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (i == 2) {
            Round(dc, x + 47, 92, 36, 4, 3, P().border, P().border);
            Round(dc, x + 47, 92, 29, 4, 3, P().accent, P().accent);
        }
        if (i == 3) {
            HGDIOBJ brush = SelectObject(dc, GetStockObject(NULL_BRUSH)), pen = SelectObject(dc, CreatePen(PS_SOLID, S(4), P().border));
            const RECT r = Box(x + 43, 60, 44, 44);
            Ellipse(dc, r.left, r.top, r.right, r.bottom);
            DeleteObject(SelectObject(dc, CreatePen(PS_SOLID, S(4), P().accent)));
            Arc(dc, r.left, r.top, r.right, r.bottom, S(x + 45), S(70), (r.left + r.right) / 2, r.top);  // counter-clockwise from 82% to the top
            DeleteObject(SelectObject(dc, pen));
            SelectObject(dc, brush);
            Picture(dc, x + 55, 72, 20, L"glyph:E962", P().text);
        }
    }
}

void DrawPrivacy(HDC dc) {
    const struct { const wchar_t *icon, *name, *text; } boxes[] = {
        { L"glyph:E7F8", L"This computer", L"Settings, history, encrypted password" },
        { L"glyph:E896", L"GitHub", L"Only the version check and updates" },
        { L"art:stream", L"EcoFlow", L"Only if you add a station" } };
    for (int i = 0; i < 3; i++) {
        const int x = 32 + i * 190;
        Round(dc, x, 34, 176, 152, 12, P().card, i ? P().border : P().green);
        Picture(dc, x + 64, 48, 48, boxes[i].icon, i ? P().text : P().green);
        Write(dc, g_text, T(boxes[i].name), Box(x, 104, 176, 22), P().text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        Write(dc, g_small, T(boxes[i].text), Box(x + 10, 130, 156, 50), P().muted, DT_CENTER | DT_WORDBREAK);
    }
}

void DrawWelcome(HDC dc) {
    Taskbar(dc, 172);
    for (int i = 0; i < 4; i++) {
        const int x = 86 + i * 116;
        Round(dc, x, 40, 100, 100, 18, P().card, P().border);
        Picture(dc, x + 26, 54, 48, kSamples[i].picture, P().text);
        Round(dc, x + 20, 118, 60, 6, 5, P().border, P().border);
        Round(dc, x + 20, 118, 60 * kSamples[i].percent / 100, 6, 5, kSamples[i].percent <= 20 ? P().red : P().green,
              kSamples[i].percent <= 20 ? P().red : P().green);
    }
}

void Paint(HDC dc) {
    RECT all{ 0, 0, S(kWidth), S(kHeight) }, top = Box(0, 0, kWidth, kPicture);
    HBRUSH bg = CreateSolidBrush(P().bg), panel = CreateSolidBrush(P().panel);
    FillRect(dc, &all, bg);
    FillRect(dc, &top, panel);
    DeleteObject(bg);
    DeleteObject(panel);
    void (*const draw[])(HDC) = { DrawWelcome, DrawCard, DrawMenu, DrawStations, DrawStyles, DrawPrivacy };
    static_assert(ARRAYSIZE(draw) == ARRAYSIZE(kPages), "one drawing per page");
    draw[g_page](dc);
    Write(dc, g_title, T(kPages[g_page].title), Box(32, 238, kWidth - 64, 34), P().text);
    Write(dc, g_text, T(kPages[g_page].text), Box(32, 278, kWidth - 64, 152), P().text, DT_LEFT | DT_WORDBREAK);
    for (int i = 0; i < kPageCount; i++) {  // page dots
        const COLORREF c = i == g_page ? P().accent : P().border;
        Round(dc, kWidth / 2 - kPageCount * 8 + i * 16, 463, 8, 8, 8, c, c);
    }
}

// ---- window -----------------------------------------------------------------------------------------

void UpdateButtons() {
    const bool last = g_page == kPageCount - 1;
    HWND back = GetDlgItem(g_wnd, IDC_BACK), next = GetDlgItem(g_wnd, IDOK);
    SetWindowTextW(back, g_page ? T(L"Back") : T(L"Skip"));
    SetWindowTextW(next, last ? T(L"Done") : T(L"Next"));
    ShowWindow(GetDlgItem(g_wnd, IDC_ECOFLOW), g_page == 3 ? SW_SHOW : SW_HIDE);
    SetWindowTextW(g_wnd, (std::wstring(L"BatteryHub - ") + T(kPages[g_page].title)).c_str());  // read by screen readers
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void Turn(int page) {
    if (page < 0 || page >= kPageCount) { DestroyWindow(g_wnd); return; }
    g_page = page;
    if (page != 3 && GetFocus() == GetDlgItem(g_wnd, IDC_ECOFLOW)) SetFocus(GetDlgItem(g_wnd, IDOK));
    UpdateButtons();
}

void MakeFonts() {
    for (HFONT* f : { &g_title, &g_text, &g_small }) if (*f) DeleteObject(*f);
    g_title = MakeFont(23, FW_SEMIBOLD);
    g_text = MakeFont(15, FW_NORMAL);
    g_small = MakeFont(13, FW_NORMAL);
}

void PlaceButtons() {
    const struct { int id, x, y, w; } places[] = { { IDC_BACK, 32, 452, 100 }, { IDOK, kWidth - 132, 452, 100 }, { IDC_ECOFLOW, 32, 402, 240 } };
    for (const auto& p : places) {
        HWND c = GetDlgItem(g_wnd, p.id);
        SetWindowPos(c, nullptr, S(p.x), S(p.y), S(p.w), S(30), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_small, TRUE);
    }
}

void ApplyTheme() {
    DWORD v = 1, size = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &v, &size);
    g_light = v != 0;
    HMODULE lib = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return;
    using AttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    BOOL dark = !g_light;
    if (auto fn = reinterpret_cast<AttributeFn>(GetProcAddress(lib, "DwmSetWindowAttribute"))) fn(g_wnd, 20, &dark, sizeof(dark));
    FreeLibrary(lib);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_wnd = h;
            HINSTANCE inst = GetModuleHandleW(nullptr);
            // Next comes first in the tab order: Enter walks through the tour.
            CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, h, (HMENU)(INT_PTR)IDOK, inst, nullptr);
            CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, h, (HMENU)(INT_PTR)IDC_BACK, inst, nullptr);
            CreateWindowExW(0, L"BUTTON", T(L"Add EcoFlow station..."), WS_CHILD | WS_TABSTOP, 0, 0, 0, 0, h, (HMENU)(INT_PTR)IDC_ECOFLOW, inst, nullptr);
            ApplyTheme();
            MakeFonts();
            PlaceButtons();
            UpdateButtons();
            return 0;
        }
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDOK: Turn(g_page + 1); break;
                case IDC_BACK: Turn(g_page - 1); break;  // "Skip" on the first page
                case IDC_ECOFLOW: PostMessageW(g_owner, g_ecoflowMsg, 0, 0); break;
                case IDCANCEL: DestroyWindow(h); break;
            }
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps), mem = CreateCompatibleDC(dc);
            RECT r;
            GetClientRect(h, &r);
            HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            Paint(mem);
            BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_CTLCOLORBTN: {  // the corners around the buttons
            static HBRUSH brush = nullptr;
            if (brush) DeleteObject(brush);
            brush = CreateSolidBrush(P().bg);
            return (LRESULT)brush;
        }
        case WM_SETTINGCHANGE:
            ApplyTheme();
            InvalidateRect(h, nullptr, TRUE);
            break;
        case WM_DPICHANGED: {
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            MakeFonts();
            PlaceButtons();
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        }
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY:
            g_wnd = nullptr;
            for (HFONT* f : { &g_title, &g_text, &g_small }) { if (*f) DeleteObject(*f); *f = nullptr; }
            memory_trim::Soon();
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

bool FirstStart() {
    HKEY key;
    DWORD values = 0, keys = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &keys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(key);
    }
    const bool first = !values && !keys;
    if (first) {
        DWORD v = 1;
        RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, kShownValue, REG_DWORD, &v, sizeof(v));
    }
    return first;
}

HWND Window() { return g_wnd; }

bool PreTranslate(MSG* msg) { return g_wnd && IsDialogMessageW(g_wnd, msg); }

void Show(HWND owner, UINT ecoflowMsg) {
    if (g_wnd) {
        SetForegroundWindow(g_wnd);
        return;
    }
    g_owner = owner;
    g_ecoflowMsg = ecoflowMsg;
    g_page = 0;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.hInstance = inst;
    wc.lpfnWndProc = Proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    POINT p{};
    GetCursorPos(&p);
    HMONITOR monitor = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(monitor, &mi);
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    // Created on that monitor first, so that its DPI is known, then sized and centred.
    HWND h = CreateWindowExW(WS_EX_APPWINDOW, kWindowClass, L"BatteryHub", style, mi.rcWork.left, mi.rcWork.top, 100, 100, nullptr, nullptr, inst, nullptr);
    if (!h) return;
    RECT want{ 0, 0, S(kWidth), S(kHeight) };
    AdjustWindowRectExForDpi(&want, style, FALSE, WS_EX_APPWINDOW, GetDpiForWindow(h));
    const int w = want.right - want.left, height = want.bottom - want.top;
    SetWindowPos(h, nullptr, std::max((int)mi.rcWork.left, (int)(mi.rcWork.left + mi.rcWork.right - w) / 2),
                 std::max((int)mi.rcWork.top, (int)(mi.rcWork.top + mi.rcWork.bottom - height) / 2), w, height, SWP_NOZORDER);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(GetDlgItem(h, IDOK));
}

}  // namespace tour
