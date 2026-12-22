#include "pictures.h"

#include <commctrl.h>
#include <commdlg.h>
#include <wincodec.h>

#include <algorithm>
#include <cwctype>
#include <map>

#include "device_aliases.h"
#include "device_art.h"
#include "i18n.h"
#include "memory_trim.h"
#include "widget.h"

namespace pictures {
namespace {

const wchar_t kSettingsKey[] = L"Software\\WirelessBattery";
const wchar_t kValue[] = L"DevicePictures";
const wchar_t kWindowClass[] = L"WirelessBatteryPictureDialog";
constexpr int kStoredSize = 256;  // the user's pictures are kept at most this large

aliases::AliasMap g_choices;  // device key -> picture id
std::map<std::pair<std::wstring, int>, Image> g_cache;

template <class I> struct Com {
    I* p = nullptr;
    ~Com() { if (p) p->Release(); }
    I** operator&() { return &p; }
    I* operator->() const { return p; }
};

bool StartsWith(const std::wstring& s, const wchar_t* prefix) { return s.rfind(prefix, 0) == 0; }

// The saved ids come from the registry, so a "file:" name must be a plain name made by Import().
std::wstring FilePath(const std::wstring& id) {
    if (!StartsWith(id, L"file:")) return L"";
    const std::wstring name = id.substr(5);
    if (name.size() < 5 || name.substr(name.size() - 4) != L".png") return L"";
    for (size_t i = 0; i + 4 < name.size(); i++)
        if (!iswxdigit(name[i])) return L"";
    wchar_t dir[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return L"";
    return std::wstring(dir) + L"\\WirelessBattery\\pictures\\" + name;
}

void Save() {
    auto data = aliases::Encode(g_choices);
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, kValue, REG_MULTI_SZ, data.data(), (DWORD)(data.size() * sizeof(wchar_t)));
}

// A copied picture that no device uses any more is deleted.
void Forget(const std::wstring& id) {
    const std::wstring path = FilePath(id);
    if (path.empty()) return;
    for (const auto& [key, used] : g_choices)
        if (used == id) return;
    DeleteFileW(path.c_str());
    g_cache.clear();
}

bool SetChoice(const std::wstring& key, const std::wstring& id) {
    auto it = g_choices.find(key);
    const std::wstring old = it == g_choices.end() ? L"" : it->second;
    if (id.empty()) g_choices.erase(key);
    else if (it != g_choices.end() || g_choices.size() < aliases::kMaxAliases) g_choices[key] = id;
    else return false;
    if (old != id) {
        Save();
        Forget(old);
    }
    return old != id;
}

// WIC needs COM on this thread; the app does not rely on it being initialised elsewhere.
struct ComScope {
    bool ok = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    ~ComScope() { if (ok) CoUninitialize(); }
};

// Decodes a picture, scaled down to fit into size x size (never enlarged beyond `size`).
bool Decode(IWICImagingFactory* wic, const std::wstring& path, int size, Image& out) {
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) return false;
    // An .ico holds several sizes: take the largest.
    UINT frames = 0, w = 0, h = 0;
    decoder->GetFrameCount(&frames);
    frame->GetSize(&w, &h);
    GUID container{};
    if (SUCCEEDED(decoder->GetContainerFormat(&container)) && IsEqualGUID(container, GUID_ContainerFormatIco))
        for (UINT i = 1; i < frames && i < 32; i++) {
            Com<IWICBitmapFrameDecode> other;
            UINT ow = 0, oh = 0;
            if (FAILED(decoder->GetFrame(i, &other)) || FAILED(other->GetSize(&ow, &oh)) || ow <= w) continue;
            std::swap(frame.p, other.p);
            w = ow;
            h = oh;
        }
    if (!w || !h || w > 20000 || h > 20000) return false;
    const double scale = std::min((double)size / w, (double)size / h);
    const UINT tw = std::max(1u, (UINT)(w * scale + 0.5)), th = std::max(1u, (UINT)(h * scale + 0.5));
    Com<IWICFormatConverter> converted;
    Com<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateFormatConverter(&converted)) ||
        FAILED(converted->Initialize(frame.p, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(converted.p, tw, th, WICBitmapInterpolationModeFant))) return false;
    out.w = (int)tw;
    out.h = (int)th;
    out.color.assign((size_t)tw * th, 0);
    if (FAILED(scaler->CopyPixels(nullptr, tw * 4, tw * th * 4, reinterpret_cast<BYTE*>(out.color.data())))) return false;
    out.a.resize(out.color.size());
    for (size_t i = 0; i < out.a.size(); i++) out.a[i] = (BYTE)(out.color[i] >> 24);
    return true;
}

// Cuts off fully transparent margins, so a logo with much empty space around it is not tiny.
bool Crop(Image& m) {
    int x0 = m.w, y0 = m.h, x1 = -1, y1 = -1;
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++)
            if (m.a[(size_t)y * m.w + x] > 8) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    if (x1 < 0) return false;
    Image c;
    c.w = x1 - x0 + 1;
    c.h = y1 - y0 + 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            c.a.push_back(m.a[(size_t)y * m.w + x]);
            c.color.push_back(m.color[(size_t)y * m.w + x]);
        }
    m = std::move(c);
    return true;
}

bool WritePng(IWICImagingFactory* wic, const std::wstring& path, Image& m) {
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> encoder;
    Com<IWICBitmapFrameEncode> frame;
    Com<IWICBitmap> bitmap;
    return SUCCEEDED(wic->CreateBitmapFromMemory(m.w, m.h, GUID_WICPixelFormat32bppPBGRA, m.w * 4, (UINT)m.color.size() * 4,
                                                 reinterpret_cast<BYTE*>(m.color.data()), &bitmap)) &&
           SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.p, WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->WriteSource(bitmap.p, nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

IWICImagingFactory* CreateWic() {
    IWICImagingFactory* wic = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    return wic;
}

// Copies the user's picture into the app's folder (small, as PNG) and returns its id, or "".
std::wstring Import(const std::wstring& source) {
    ComScope com;
    Com<IWICImagingFactory> wic;
    wic.p = CreateWic();
    Image m;
    if (!wic.p || !Decode(wic.p, source, kStoredSize, m) || !Crop(m)) return L"";
    unsigned long long hash = 14695981039346656037ull;  // named by content: the same picture is stored once
    for (DWORD v : m.color) { hash ^= v; hash *= 1099511628211ull; }
    wchar_t name[32];
    swprintf(name, 32, L"%016llx.png", hash);
    const std::wstring id = std::wstring(L"file:") + name, path = FilePath(id);
    if (path.empty()) return L"";
    const std::wstring folder = path.substr(0, path.rfind(L'\\'));
    CreateDirectoryW(folder.substr(0, folder.rfind(L'\\')).c_str(), nullptr);
    CreateDirectoryW(folder.c_str(), nullptr);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && !WritePng(wic.p, path, m)) {
        DeleteFileW(path.c_str());
        return L"";
    }
    g_cache.clear();  // it may have been looked for before it existed
    return id;
}

HFONT SymbolFont(int px) {
    for (const wchar_t* face : { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" }) {
        HFONT f = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, f);
        wchar_t got[LF_FACESIZE] = {};
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, old);
        DeleteDC(dc);
        if (!_wcsicmp(got, face) || !wcscmp(face, L"Segoe MDL2 Assets")) return f;
        DeleteObject(f);
    }
    return nullptr;
}

// ---- window -----------------------------------------------------------------------------------

enum : int { IDC_LIST = 100, IDC_FILE };

struct State {
    std::vector<std::wstring> ids;  // list order; "" = automatic
    std::wstring automatic;         // the picture "Automatic" stands for
    std::wstring current, result;
    wchar_t fallback = 0;
    HWND list = nullptr;
    HIMAGELIST images = nullptr;
    int tile = 0;
    bool accepted = false;
};

void AddTile(State& st, const std::wstring& id, const wchar_t* label) {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, st.tile, st.tile);
    HGDIOBJ old = SelectObject(dc, bmp);
    RECT r{ 0, 0, st.tile, st.tile };
    FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
    InflateRect(&r, -st.tile / 12, -st.tile / 12);
    Draw(dc, r, id.empty() ? st.automatic : id, st.fallback, GetSysColor(COLOR_WINDOWTEXT));
    SelectObject(dc, old);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_IMAGE;
    item.iItem = (int)st.ids.size();
    item.iImage = ImageList_Add(st.images, bmp, nullptr);
    item.pszText = const_cast<wchar_t*>(label);
    DeleteObject(bmp);
    SendMessageW(st.list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    st.ids.push_back(id);
}

void Select(State& st, size_t index) {
    LVITEMW item{};
    item.stateMask = item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(st.list, LVM_SETITEMSTATE, index, (LPARAM)&item);
    SendMessageW(st.list, LVM_ENSUREVISIBLE, index, FALSE);
}

void PickFile(HWND hwnd, State& st) {
    wchar_t file[1024] = {};
    std::wstring filter = std::wstring(T(L"Pictures")) + L'\0' + L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.ico;*.webp" + L'\0';
    OPENFILENAMEW ofn{ sizeof(ofn) };
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = ARRAYSIZE(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&ofn)) return;
    const std::wstring id = Import(file);
    if (id.empty()) {
        MessageBoxW(hwnd, T(L"This picture could not be opened."), T(L"Change picture"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    size_t at = std::find(st.ids.begin(), st.ids.end(), id) - st.ids.begin();
    if (at == st.ids.size()) AddTile(st, id, T(L"Your picture"));
    Select(st, at);
    SetFocus(st.list);
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        return TRUE;
    }
    State* st = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);
    auto accept = [&] {
        int i = (int)SendMessageW(st->list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
        if (i < 0 || i >= (int)st->ids.size()) return;
        st->result = st->ids[i];
        st->accepted = true;
        DestroyWindow(hwnd);
    };
    switch (msg) {
        case WM_CREATE: {
            HINSTANCE inst = GetModuleHandleW(nullptr);
            const int dpi = GetDpiForWindow(hwnd);
            auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
            HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
                HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hwnd,
                                         (HMENU)(INT_PTR)id, inst, nullptr);
                SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
                return c;
            };
            st->list = add(WC_LISTVIEWW, T(L"Picture"), LVS_ICON | LVS_SINGLESEL | LVS_AUTOARRANGE | LVS_SHOWSELALWAYS | WS_TABSTOP,
                           16, 16, 500, 356, IDC_LIST, WS_EX_CLIENTEDGE);
            add(L"BUTTON", T(L"Your own picture..."), WS_TABSTOP, 16, 386, 190, 29, IDC_FILE);
            add(L"BUTTON", T(L"Save"), BS_DEFPUSHBUTTON | WS_TABSTOP, 338, 386, 85, 29, IDOK);
            add(L"BUTTON", T(L"Cancel"), WS_TABSTOP, 431, 386, 85, 29, IDCANCEL);
            st->tile = S(44);
            st->images = ImageList_Create(st->tile, st->tile, ILC_COLOR24, 32, 8);
            SendMessageW(st->list, LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)st->images);
            SendMessageW(st->list, LVM_SETICONSPACING, 0, MAKELPARAM(S(94), S(86)));
            AddTile(*st, L"", T(L"Automatic"));
            size_t count = 0;
            const device_art::Icon* art = device_art::All(count);
            for (size_t i = 0; i < count; i++) AddTile(*st, std::wstring(L"art:") + art[i].id, T(art[i].name));
            static const struct { const wchar_t *id, *name; } kSymbols[] = {
                { L"glyph:E962", L"Mouse" }, { L"glyph:E7F6", L"Headset" }, { L"glyph:E765", L"Keyboard" },
                { L"glyph:E7FC", L"Gamepad" }, { L"glyph:E8EA", L"Phone" }, { L"glyph:E70A", L"Tablet" },
                { L"glyph:E7F8", L"Laptop" }, { L"glyph:E7F5", L"Speaker" }, { L"glyph:E720", L"Microphone" },
                { L"glyph:E722", L"Camera" }, { L"glyph:E80F", L"Home" }, { L"glyph:E945", L"Bolt" },
                { L"glyph:EB51", L"Heart" }, { L"glyph:E734", L"Star" },
            };
            for (const auto& s : kSymbols) AddTile(*st, s.id, T(s.name));
            for (const auto& [key, id] : g_choices)  // pictures of other devices can be reused
                if (StartsWith(id, L"file:") && std::find(st->ids.begin(), st->ids.end(), id) == st->ids.end() && Render(id, 16).w)
                    AddTile(*st, id, T(L"Your picture"));
            size_t at = std::find(st->ids.begin(), st->ids.end(), st->current) - st->ids.begin();
            Select(*st, at < st->ids.size() ? at : 0);
            return 0;
        }
        case WM_NOTIFY:
            if (reinterpret_cast<NMHDR*>(lp)->idFrom == IDC_LIST && reinterpret_cast<NMHDR*>(lp)->code == NM_DBLCLK) accept();
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_FILE) PickFile(hwnd, *st);
            else if (LOWORD(wp) == IDOK) accept();
            else if (LOWORD(wp) == IDCANCEL) DestroyWindow(hwnd);
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_NCDESTROY:
            if (st->images) ImageList_Destroy(st->images);
            st->images = nullptr;
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void Load() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kValue, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < 2 * sizeof(wchar_t) || size > 256 * 1024 || size % sizeof(wchar_t)) return;
    std::vector<wchar_t> data(size / sizeof(wchar_t), 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kValue, RRF_RT_REG_MULTI_SZ, nullptr, data.data(), &size) == ERROR_SUCCESS)
        g_choices = aliases::Decode(data.data(), size / sizeof(wchar_t));
}

std::wstring IdFor(const DeviceStatus& s) {
    auto it = g_choices.find(s.key);
    if (it != g_choices.end()) return it->second;
    return StartsWith(s.key, L"ecoflow:") ? L"art:" + device_art::ForEcoFlowModel(s.name) : L"";
}

bool HasChoice(const std::wstring& key) { return g_choices.count(key) != 0; }
void Reset(const std::wstring& key) { SetChoice(key, L""); }

wchar_t GlyphOf(const std::wstring& id) {
    return StartsWith(id, L"glyph:") ? (wchar_t)std::wcstoul(id.c_str() + 6, nullptr, 16) : 0;
}

const Image& Render(const std::wstring& id, int size) {
    static const Image kNone;
    if (id.empty() || size < 1 || GlyphOf(id)) return kNone;
    auto key = std::make_pair(id, size);
    auto it = g_cache.find(key);
    if (it != g_cache.end()) return it->second;
    if (g_cache.size() > 128) g_cache.clear();
    Image m;
    if (StartsWith(id, L"art:")) {
        if (const device_art::Icon* icon = device_art::Find(id.substr(4))) {
            device_art::Coverage c = device_art::Render(*icon, size);
            m.w = c.w;
            m.h = c.h;
            m.a = std::move(c.a);
        }
    } else if (const std::wstring path = FilePath(id); !path.empty()) {
        ComScope com;
        Com<IWICImagingFactory> wic;
        wic.p = CreateWic();
        if (!wic.p || !Decode(wic.p, path, size, m)) m = Image{};
    }
    return g_cache[key] = std::move(m);  // a missing file is remembered too: it is not looked for at every paint
}

void Draw(HDC dc, const RECT& r, const std::wstring& id, wchar_t fallback, COLORREF color) {
    const int size = std::min(r.right - r.left, r.bottom - r.top);
    const Image& m = Render(id, size);
    if (!m.w) {
        const wchar_t glyph = GlyphOf(id) ? GlyphOf(id) : fallback;
        HFONT font = SymbolFont(size * 9 / 10);
        HGDIOBJ old = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, color);
        RECT t = r;
        DrawTextW(dc, &glyph, 1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        SelectObject(dc, old);
        DeleteObject(font);
        return;
    }
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), m.w, -m.h, 1, 32, BI_RGB };
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    if (HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0)) {
        auto* p = static_cast<DWORD*>(bits);
        for (size_t i = 0; i < m.a.size(); i++) {
            const DWORD a = m.a[i];
            p[i] = !m.color.empty() ? m.color[i]
                 : (a << 24) | ((GetRValue(color) * a / 255) << 16) | ((GetGValue(color) * a / 255) << 8) | (GetBValue(color) * a / 255);
        }
        HGDIOBJ old = SelectObject(mem, bmp);
        BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(dc, (r.left + r.right - m.w) / 2, (r.top + r.bottom - m.h) / 2, m.w, m.h, mem, 0, 0, m.w, m.h, blend);
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
}

bool Choose(HWND owner, const DeviceStatus& s, const std::wstring& name, wchar_t fallback) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.hInstance = inst;
    wc.lpfnWndProc = Proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const int dpi = owner ? GetDpiForWindow(owner) : 96;
    RECT want{ 0, 0, MulDiv(532, dpi, 96), MulDiv(429, dpi, 96) };
    AdjustWindowRectExForDpi(&want, WS_CAPTION | WS_SYSMENU | WS_POPUP, FALSE, WS_EX_DLGMODALFRAME, dpi);
    const int width = want.right - want.left, height = want.bottom - want.top;
    POINT p{};
    GetCursorPos(&p);
    MONITORINFO mi{ sizeof(mi) };
    RECT area{};
    if (GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) area = mi.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const int x = std::max((int)area.left, (int)(area.left + (area.right - area.left - width) / 2));
    const int y = std::max((int)area.top, (int)(area.top + (area.bottom - area.top - height) / 2));

    const std::wstring key = s.key;
    State st;
    st.fallback = fallback;
    auto it = g_choices.find(key);
    if (it != g_choices.end()) st.current = it->second;
    st.automatic = StartsWith(key, L"ecoflow:") ? L"art:" + device_art::ForEcoFlowModel(s.name) : L"";
    const std::wstring title = std::wstring(T(L"Change picture")) + L" - " + name;
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME, kWindowClass, title.c_str(), WS_CAPTION | WS_SYSMENU | WS_POPUP,
                                  x, y, width, height, owner, nullptr, inst, &st);
    if (!dialog) return false;
    const bool ownerEnabled = owner && IsWindowEnabled(owner);
    if (ownerEnabled) EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    SetForegroundWindow(dialog);
    SetFocus(st.list);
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
    const bool changed = st.accepted && SetChoice(key, st.result);
    for (const auto& id : st.ids) Forget(id);  // imported but not chosen in the end
    memory_trim::Soon();
    return changed;
}

}  // namespace pictures
