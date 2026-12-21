#include "ecoflow_dialog.h"

#include <algorithm>
#include <string>
#include <vector>

#include "drivers/ecoflow.h"
#include "drivers/ecoflow_net.h"
#include "i18n.h"
#include "memory_trim.h"

namespace {
constexpr wchar_t kWindowClass[] = L"WirelessBatteryEcoFlowDialog";

enum : int {
    IDC_ACCOUNT = 100, IDC_DEVELOPER, IDC_EMAIL, IDC_PASSWORD, IDC_ACCESS, IDC_SECRET, IDC_SERIAL, IDC_REGION, IDC_LOG,
    IDC_LBL_EMAIL, IDC_LBL_PASSWORD, IDC_LBL_ACCESS, IDC_LBL_SECRET, IDC_DELETE,
};

struct State {
    ecoflow::DriverSettings settings;  // every station; the window edits settings.stations[index]
    int index = -1;                    // -1: a new station (appended on Save)
    ecoflow::EcoConfig draft;          // what the fields start with
    bool accepted = false;
    HWND focus = nullptr;
};

State* GetState(HWND h) { return reinterpret_cast<State*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

std::string Text(HWND dlg, int id, bool trim = true) {
    HWND h = GetDlgItem(dlg, id);
    int n = GetWindowTextLengthW(h);
    std::vector<wchar_t> b((size_t)n + 1, 0);
    GetWindowTextW(h, b.data(), (int)b.size());
    std::string s = ecoflow::WideToUtf8(b.data());
    if (trim) {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(0, 1);
    }
    return s;
}

void EnableFields(HWND dlg) {
    bool account = SendDlgItemMessageW(dlg, IDC_ACCOUNT, BM_GETCHECK, 0, 0) == BST_CHECKED;
    for (int id : { IDC_EMAIL, IDC_PASSWORD, IDC_LBL_EMAIL, IDC_LBL_PASSWORD }) EnableWindow(GetDlgItem(dlg, id), account);
    for (int id : { IDC_ACCESS, IDC_SECRET, IDC_LBL_ACCESS, IDC_LBL_SECRET }) EnableWindow(GetDlgItem(dlg, id), !account);
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        return TRUE;
    }
    State* st = GetState(hwnd);
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
        case WM_CREATE: {
            HINSTANCE inst = GetModuleHandleW(nullptr);
            const int dpi = GetDpiForWindow(hwnd);
            auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
            HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id,
                           DWORD ex = 0) {
                HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hwnd,
                                         (HMENU)(INT_PTR)id, inst, nullptr);
                SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
                return c;
            };
            const auto& c = st->draft;
            int y = 14;
            add(L"STATIC", T(L"Connect with:"), 0, 16, y, 400, 20, 0);
            y += 24;
            add(L"BUTTON", T(L"EcoFlow app account (e-mail and password)"), BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 24, y, 392, 22, IDC_ACCOUNT);
            y += 24;
            add(L"BUTTON", T(L"Developer keys (developer.ecoflow.com)"), BS_AUTORADIOBUTTON, 24, y, 392, 22, IDC_DEVELOPER);
            y += 34;
            const DWORD edit = WS_TABSTOP | ES_AUTOHSCROLL | WS_GROUP;
            struct Row { int label, id; const wchar_t* text; const std::string* value; DWORD extra; };
            const Row rows[] = {
                { IDC_LBL_EMAIL, IDC_EMAIL, T(L"E-mail:"), &c.email, 0 },
                { IDC_LBL_PASSWORD, IDC_PASSWORD, T(L"Password:"), &c.password, ES_PASSWORD },
                { IDC_LBL_ACCESS, IDC_ACCESS, T(L"Access Key:"), &c.accessKey, 0 },
                { IDC_LBL_SECRET, IDC_SECRET, T(L"Secret Key:"), &c.secretKey, ES_PASSWORD },
                { 0, IDC_SERIAL, T(L"Serial number:"), &c.serial, ES_UPPERCASE },
            };
            for (const auto& r : rows) {
                add(L"STATIC", r.text, 0, 16, y + 4, 120, 20, r.label);
                add(L"EDIT", ecoflow::Utf8ToWide(*r.value).c_str(), edit | r.extra, 140, y, 276, 25, r.id, WS_EX_CLIENTEDGE);
                y += 32;
            }
            add(L"STATIC", T(L"EcoFlow app: the device, then Settings, About (e.g. BK12... STREAM Pro, R331... DELTA 2)"), 0,
                140, y - 4, 276, 36, 0);
            y += 40;
            add(L"STATIC", T(L"Server:"), 0, 16, y + 4, 120, 20, 0);
            HWND region = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 140, y, 276, 200, IDC_REGION);
            SendMessageW(region, CB_ADDSTRING, 0, (LPARAM)T(L"Automatic"));
            SendMessageW(region, CB_ADDSTRING, 0, (LPARAM)T(L"Europe (api-e.ecoflow.com)"));
            SendMessageW(region, CB_ADDSTRING, 0, (LPARAM)T(L"Other regions (api.ecoflow.com)"));
            SendMessageW(region, CB_SETCURSEL, c.apiHost == "api-e.ecoflow.com" ? 1 : c.apiHost == "api.ecoflow.com" ? 2 : 0, 0);
            y += 36;
            HWND log = add(L"BUTTON", T(L"Write a diagnostic log"), BS_AUTOCHECKBOX | WS_TABSTOP, 16, y, 400, 22, IDC_LOG);
            SendMessageW(log, BM_SETCHECK, st->settings.log ? BST_CHECKED : BST_UNCHECKED, 0);
            y += 30;
            add(L"STATIC",
                T(L"The password and Secret Key are stored encrypted (Windows DPAPI) and sent only to EcoFlow."),
                0, 16, y, 400, 48, 0);
            y += 56;
            if (st->index >= 0) add(L"BUTTON", T(L"Delete station"), WS_TABSTOP, 16, y, 120, 29, IDC_DELETE);
            add(L"BUTTON", T(L"Save"), BS_DEFPUSHBUTTON | WS_TABSTOP, 238, y, 85, 29, IDOK);
            add(L"BUTTON", T(L"Cancel"), WS_TABSTOP, 331, y, 85, 29, IDCANCEL);
            SendDlgItemMessageW(hwnd, c.mode == ecoflow::EcoAuthMode::Developer ? IDC_DEVELOPER : IDC_ACCOUNT, BM_SETCHECK,
                                BST_CHECKED, 0);
            EnableFields(hwnd);
            // A new station already has the account of the last one: only the serial number is missing.
            bool haveAccount = c.mode == ecoflow::EcoAuthMode::Developer ? !c.accessKey.empty() : !c.email.empty();
            st->focus = GetDlgItem(hwnd, haveAccount ? IDC_SERIAL
                                         : c.mode == ecoflow::EcoAuthMode::Developer ? IDC_ACCESS : IDC_EMAIL);
            return 0;
        }
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_ACCOUNT:
                case IDC_DEVELOPER: EnableFields(hwnd); return 0;
                case IDC_DELETE: {
                    auto& list = st->settings.stations;
                    if (st->index < 0 || st->index >= (int)list.size()) return 0;
                    std::wstring question = TF(L"Delete the EcoFlow station {serial}?",
                                               { { L"serial", ecoflow::Utf8ToWide(list[st->index].serial) } });
                    if (MessageBoxW(hwnd, question.c_str(), T(L"EcoFlow station"), MB_YESNO | MB_ICONQUESTION) != IDYES)
                        return 0;
                    list.erase(list.begin() + st->index);
                    ecoflow::SaveDriverSettings(st->settings);
                    st->accepted = true;
                    DestroyWindow(hwnd);
                    return 0;
                }
                case IDOK: {
                    ecoflow::DriverSettings s = st->settings;
                    ecoflow::EcoConfig c;
                    c.mode = SendDlgItemMessageW(hwnd, IDC_DEVELOPER, BM_GETCHECK, 0, 0) == BST_CHECKED
                                 ? ecoflow::EcoAuthMode::Developer : ecoflow::EcoAuthMode::Account;
                    c.email = Text(hwnd, IDC_EMAIL);
                    c.password = Text(hwnd, IDC_PASSWORD, false);
                    c.accessKey = Text(hwnd, IDC_ACCESS);
                    c.secretKey = Text(hwnd, IDC_SECRET);
                    c.serial = Text(hwnd, IDC_SERIAL);
                    int sel = (int)SendDlgItemMessageW(hwnd, IDC_REGION, CB_GETCURSEL, 0, 0);
                    c.apiHost = sel == 1 ? "api-e.ecoflow.com" : sel == 2 ? "api.ecoflow.com" : "";
                    s.log = SendDlgItemMessageW(hwnd, IDC_LOG, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    if (!c.Complete()) {
                        MessageBoxW(hwnd, T(L"Fill in every field for the chosen way to connect and the serial number."),
                                    T(L"EcoFlow station"), MB_OK | MB_ICONINFORMATION);
                        return 0;
                    }
                    for (size_t i = 0; i < s.stations.size(); ++i) {
                        if ((int)i == st->index || _stricmp(s.stations[i].serial.c_str(), c.serial.c_str()) != 0) continue;
                        MessageBoxW(hwnd, T(L"This station has already been added."), T(L"EcoFlow station"),
                                    MB_OK | MB_ICONINFORMATION);
                        return 0;
                    }
                    // Stations of the same account share its password (or Secret Key): a new one is
                    // taken over by all of them, so changing it once is enough.
                    for (auto& other : s.stations) {
                        if (c.mode == ecoflow::EcoAuthMode::Account && other.mode == c.mode &&
                            _stricmp(other.email.c_str(), c.email.c_str()) == 0)
                            other.password = c.password;
                        if (c.mode == ecoflow::EcoAuthMode::Developer && other.mode == c.mode && other.accessKey == c.accessKey)
                            other.secretKey = c.secretKey;
                    }
                    if (st->index >= 0 && st->index < (int)s.stations.size()) s.stations[st->index] = c;
                    else s.stations.push_back(c);
                    ecoflow::SaveDriverSettings(s);
                    st->accepted = true;
                    DestroyWindow(hwnd);
                    return 0;
                }
                case IDCANCEL: DestroyWindow(hwnd); return 0;
            }
            break;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace

bool ShowEcoFlowStation(HWND owner, int index) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.hInstance = inst;
    wc.lpfnWndProc = Proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const int dpi = owner ? GetDpiForWindow(owner) : 96;
    RECT want{ 0, 0, MulDiv(432, dpi, 96), MulDiv(520, dpi, 96) };
    AdjustWindowRectExForDpi(&want, WS_CAPTION | WS_SYSMENU | WS_POPUP, FALSE, WS_EX_DLGMODALFRAME, dpi);
    const int width = want.right - want.left, height = want.bottom - want.top;
    POINT p{};
    GetCursorPos(&p);
    MONITORINFO mi{ sizeof(mi) };
    RECT area{};
    if (GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) area = mi.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    int x = std::max((int)area.left, (int)(area.left + (area.right - area.left - width) / 2));
    int y = std::max((int)area.top, (int)(area.top + (area.bottom - area.top - height) / 2));

    State state;
    state.settings = ecoflow::LoadDriverSettings();
    const auto& list = state.settings.stations;
    if (index >= (int)list.size()) index = -1;
    state.index = index;
    if (index >= 0) {
        state.draft = list[index];
    } else if (!list.empty()) {
        state.draft = list.back();  // same account as the last station; a new serial number
        state.draft.serial.clear();
    } else {
        state.draft.apiHost.clear();  // automatic
    }
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME, kWindowClass,
                                  index >= 0 ? T(L"EcoFlow station") : T(L"Add EcoFlow station"),
                                  WS_CAPTION | WS_SYSMENU | WS_POPUP, x, y, width, height, owner, nullptr, inst, &state);
    if (!dialog) return false;
    const bool ownerEnabled = owner && IsWindowEnabled(owner);
    if (ownerEnabled) EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    SetForegroundWindow(dialog);
    if (state.focus) SetFocus(state.focus);
    MSG msg{};
    while (IsWindow(dialog)) {
        BOOL code = GetMessageW(&msg, nullptr, 0, 0);
        if (code <= 0) {
            if (code == 0) PostQuitMessage((int)msg.wParam);
            break;
        }
        if (!IsDialogMessageW(dialog, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    if (ownerEnabled) EnableWindow(owner, TRUE);
    memory_trim::Soon();
    return state.accepted;
}
