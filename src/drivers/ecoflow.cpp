// EcoFlow power stations and home batteries (STREAM, DELTA, RIVER, DELTA Pro, PowerStream, WAVE,
// Glacier, ...), read from the EcoFlow cloud: the devices only talk to EcoFlow's servers (only
// STREAM 5000 has Modbus TCP).
//
// Any number of stations ("EcoFlow" in the menu), each with one of two ways in:
//  * the EcoFlow app account (e-mail + password): log in like the phone app, then receive the
//    station's live data over MQTT. Unofficial; login, MQTT topics, the JSON keys of the older
//    models and the protobuf layouts of the newer ones follow hassio-ecoflow-cloud
//    (github.com/tolwi/hassio-ecoflow-cloud, api/private_api.py, devices/internal/*.py and
//    devices/internal/proto/*.proto); serial prefixes follow ha-ef-ble.
//  * Developer API keys from developer.ecoflow.com: signed HTTPS GET /iot-open/sign/device/quota/all
//    (signing and quota keys as in hassio-ecoflow-cloud api/public_api.py and devices/public/*.py).
// Read-only: the driver never sends a command that changes anything on the station; the only
// requests are "send me the current values" (JSON latestQuotas and the empty protobuf header).
#include "ecoflow.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <memory>
#include <mutex>
#include <vector>

#include "drivers.h"
#include "ecoflow_net.h"
#include "ecoflow_worker.h"

namespace ecoflow {
namespace {
const wchar_t* kKey = L"Software\\WirelessBattery\\EcoFlow";
const wchar_t* kStationsKey = L"Software\\WirelessBattery\\EcoFlow\\Stations";

// The charging flag shown to BatteryHub changes only once the new value has held for a while.
// Some stations report their power in several messages; a one-off "not charging" in between must not
// re-arm the low-battery alert (it fires again on every flip, see alerts::EvaluateLow).
struct ChargeDebounce {
    bool known = false, shown = false, pending = false;
    time_t pendingSince = 0;
    bool Update(bool now, time_t t) {
        if (!known) { known = true; shown = now; pendingSince = 0; return shown; }
        if (now == shown) { pendingSince = 0; return shown; }
        if (pendingSince == 0 || pending != now) { pending = now; pendingSince = t; return shown; }
        if (t - pendingSince >= 90) { shown = now; pendingSince = 0; }
        return shown;
    }
};

// One configured station and its connection.
struct Station {
    EcoConfig cfg;
    std::unique_ptr<EcoWorker> worker;
    ChargeDebounce charge;
    int lastPercent = -2, lastState = -2;
};

std::mutex g_lock;
std::vector<std::unique_ptr<Station>> g_stations;  // pointers stay put while the vector changes
DriverSettings g_settings;
bool g_loaded = false;
void (*g_callback)() = nullptr;

std::string ReadBin(HKEY k, const wchar_t* name) {
    DWORD type = 0, size = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS || size == 0) return "";
    std::string v(size, '\0');
    if (RegQueryValueExW(k, name, nullptr, &type, (BYTE*)&v[0], &size) != ERROR_SUCCESS) return "";
    v.resize(size);
    return v;
}

std::string ReadStr(HKEY k, const wchar_t* name) {
    std::string raw = ReadBin(k, name);
    std::wstring w((const wchar_t*)raw.data(), raw.size() / sizeof(wchar_t));
    while (!w.empty() && w.back() == L'\0') w.pop_back();
    return WideToUtf8(w);
}

DWORD ReadDword(HKEY k, const wchar_t* name) {
    DWORD v = 0, size = sizeof v, type = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, (BYTE*)&v, &size) != ERROR_SUCCESS || type != REG_DWORD) return 0;
    return v;
}

void WriteStr(HKEY k, const wchar_t* name, const std::string& v) {
    std::wstring w = Utf8ToWide(v);
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)w.c_str(), (DWORD)((w.size() + 1) * sizeof(wchar_t)));
}

void WriteBin(HKEY k, const wchar_t* name, const std::string& v) {
    RegSetValueExW(k, name, 0, REG_BINARY, (const BYTE*)v.data(), (DWORD)v.size());
}

void WriteDword(HKEY k, const wchar_t* name, DWORD v) {
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v);
}

EcoConfig ReadConfig(HKEY k) {
    EcoConfig c;
    c.mode = ReadDword(k, L"Mode") == 1 ? EcoAuthMode::Developer : EcoAuthMode::Account;
    c.email = ReadStr(k, L"Email");
    c.password = DpapiUnprotect(ReadBin(k, L"Password"));
    c.accessKey = ReadStr(k, L"AccessKey");
    c.secretKey = DpapiUnprotect(ReadBin(k, L"SecretKey"));
    c.serial = ReadStr(k, L"Serial");
    c.apiHost = ReadStr(k, L"ApiHost");
    return c;
}

void WriteConfig(HKEY k, const EcoConfig& c) {
    WriteDword(k, L"Mode", c.mode == EcoAuthMode::Developer ? 1 : 0);
    WriteStr(k, L"Email", c.email);
    WriteBin(k, L"Password", DpapiProtect(c.password));
    WriteStr(k, L"AccessKey", c.accessKey);
    WriteBin(k, L"SecretKey", DpapiProtect(c.secretKey));
    WriteStr(k, L"Serial", c.serial);
    WriteStr(k, L"ApiHost", c.apiHost);
}

bool SameConfig(const EcoConfig& a, const EcoConfig& b) {
    return a.mode == b.mode && a.email == b.email && a.password == b.password && a.accessKey == b.accessKey &&
           a.secretKey == b.secretKey && a.serial == b.serial && a.apiHost == b.apiHost;
}

// Pokes the app when something it shows changed (not on every MQTT message).
void OnWorkerChange(Station* station) {
    void (*cb)() = nullptr;
    {
        std::lock_guard<std::mutex> g(g_lock);
        bool alive = false;
        for (const auto& st : g_stations) alive |= st.get() == station;
        if (!alive || !station->worker) return;
        EcoStatus s = station->worker->Status();
        if (s.percent == station->lastPercent && s.ChargeState() == station->lastState) return;
        station->lastPercent = s.percent;
        station->lastState = s.ChargeState();
        cb = g_callback;
    }
    if (cb) cb();
}

// Must hold g_lock. Brings the running connections in line with g_settings: unchanged stations keep
// their connection, the rest are (re)started. Stations that have to go are handed back, to be stopped
// after the lock is released (their threads may be waiting for g_lock in OnWorkerChange, which then
// finds them gone from g_stations and leaves them alone).
[[nodiscard]] std::vector<std::unique_ptr<Station>> ApplyLocked() {
    std::vector<std::unique_ptr<Station>> next;
    for (const auto& cfg : g_settings.stations) {
        if (!cfg.Complete()) continue;
        std::unique_ptr<Station> st;
        for (auto& old : g_stations)
            if (old && SameConfig(old->cfg, cfg)) { st = std::move(old); break; }
        if (!st) {
            st = std::make_unique<Station>();
            st->cfg = cfg;
            Station* raw = st.get();
            st->worker = std::make_unique<EcoWorker>();
            st->worker->Start([raw] { OnWorkerChange(raw); });
            st->worker->SetConfig(cfg);
        }
        st->worker->SetLogFile(g_settings.log ? LogPath(cfg.serial) : L"");
        next.push_back(std::move(st));
    }
    std::vector<std::unique_ptr<Station>> removed;
    for (auto& old : g_stations)
        if (old) removed.push_back(std::move(old));
    g_stations = std::move(next);
    return removed;
}

void EnsureLoadedLocked() {
    if (g_loaded) return;
    g_settings = LoadDriverSettings();
    g_loaded = true;
    (void)ApplyLocked();  // nothing to stop on the first load
}

std::wstring ModelName(const std::string& serial) {
    std::string model = ecoflow::ModelFromSerial(serial);
    return model.empty() ? L"EcoFlow" : L"EcoFlow " + ecoflow::Utf8ToWide(model);
}

std::wstring Minutes(int m) {
    return m >= 60 ? std::to_wstring(m / 60) + L" h " + std::to_wstring(m % 60) + L" min" : std::to_wstring(m) + L" min";
}
}  // namespace

std::wstring LogPath(const std::string& serial) {
    wchar_t appdata[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring dir = std::wstring(appdata) + L"\\WirelessBattery";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring name;
    for (char c : serial)
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) name += (wchar_t)c;
    return dir + L"\\ecoflow" + (name.empty() ? L"" : L"-" + name) + L".log";
}

DriverSettings LoadDriverSettings() {
    DriverSettings s;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return s;
    s.log = ReadDword(k, L"Log") != 0;
    // Versions with a single station kept it right in the EcoFlow key.
    EcoConfig legacy = ReadConfig(k);
    RegCloseKey(k);
    HKEY list;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStationsKey, 0, KEY_READ, &list) == ERROR_SUCCESS) {
        for (int i = 0; i < 64; ++i) {
            HKEY one;
            if (RegOpenKeyExW(list, std::to_wstring(i).c_str(), 0, KEY_READ, &one) != ERROR_SUCCESS) break;
            EcoConfig c = ReadConfig(one);
            RegCloseKey(one);
            if (!c.serial.empty()) s.stations.push_back(c);
        }
        RegCloseKey(list);
    } else if (!legacy.serial.empty()) {
        s.stations.push_back(legacy);
    }
    return s;
}

void SaveDriverSettings(const DriverSettings& s) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        WriteDword(k, L"Log", s.log ? 1 : 0);
        // The single-station values are now under Stations\0.
        for (const wchar_t* name : { L"Mode", L"Email", L"Password", L"AccessKey", L"SecretKey", L"Serial", L"ApiHost" })
            RegDeleteValueW(k, name);
        RegCloseKey(k);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, kStationsKey);
    for (size_t i = 0; i < s.stations.size(); ++i) {
        std::wstring path = std::wstring(kStationsKey) + L"\\" + std::to_wstring(i);
        HKEY one;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &one, nullptr) != ERROR_SUCCESS)
            continue;
        WriteConfig(one, s.stations[i]);
        RegCloseKey(one);
    }
    std::vector<std::unique_ptr<Station>> removed;
    {
        std::lock_guard<std::mutex> g(g_lock);
        g_settings = s;
        g_loaded = true;
        removed = ApplyLocked();
    }
    for (auto& st : removed)
        if (st->worker) st->worker->Stop();  // joins the thread; the Station is freed only afterwards
}

void SetChangeCallback(void (*callback)()) {
    std::lock_guard<std::mutex> g(g_lock);
    g_callback = callback;
}

void Shutdown() {
    std::vector<std::unique_ptr<Station>> stop;
    {
        std::lock_guard<std::mutex> g(g_lock);
        stop = std::move(g_stations);
        g_stations.clear();
    }
    for (auto& st : stop)
        if (st && st->worker) st->worker->Stop();
}

}  // namespace ecoflow

void PollEcoFlow(PollContext& ctx) {
    using namespace ecoflow;
    struct Reading { EcoStatus s; std::string serial; bool charging = false; };
    std::vector<Reading> readings;
    {
        std::lock_guard<std::mutex> g(g_lock);
        EnsureLoadedLocked();
        for (auto& st : g_stations) {
            if (!st || !st->worker) continue;
            Reading r;
            r.s = st->worker->Status();
            r.serial = st->cfg.serial;
            if (r.s.percent >= 0) r.charging = st->charge.Update(r.s.Charging(), time(nullptr));
            readings.push_back(r);
        }
    }
    for (const auto& r : readings) {
        const EcoStatus& s = r.s;
        const bool charging = r.charging;
        DeviceStatus d;
        d.key = L"ecoflow:" + ecoflow::Utf8ToWide(r.serial);
        d.name = ModelName(r.serial);
        d.via = L"EcoFlow cloud";
        d.kind = DeviceKind::Other;
        d.graceSec = 15 * 60;  // keep the last level through a cloud hiccup
        // A reading older than 30 minutes is not shown as current; the app keeps the last known one.
        bool fresh = s.updatedUnix && time(nullptr) - s.updatedUnix < 30 * 60;
        if (s.percent >= 0 && fresh) {
            d.percent = s.percent;
            d.charging = charging;
            d.full = charging && s.percent >= 100;
            std::wstring detail;
            if (s.hasWatts && std::fabs(s.batteryWatts) >= 1)
                detail = L"Battery " + std::to_wstring((int)std::lround(std::fabs(s.batteryWatts))) + L" W";
            else if (s.inWatts >= 1 || s.outWatts >= 1)
                detail = L"In " + std::to_wstring((int)std::lround(std::max(0.0f, s.inWatts))) + L" W, out " +
                         std::to_wstring((int)std::lround(std::max(0.0f, s.outWatts))) + L" W";
            int remain = s.ChargeState() == (charging ? 2 : 1) ? s.RemainMinutes() : -1;
            if (remain >= 0)
                detail += (detail.empty() ? L"" : L", ") + std::wstring(charging ? L"full in " : L"empty in ") + Minutes(remain);
            d.detail = detail;
        } else if (!s.error.empty() && s.error != "Not configured") {
            d.note = ecoflow::Utf8ToWide(s.error);
        } else if (s.percent < 0) {
            d.note = L"Connecting to EcoFlow...";
        }
        ctx.out.push_back(d);
    }
}
