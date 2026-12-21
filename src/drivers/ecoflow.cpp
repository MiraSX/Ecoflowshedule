// EcoFlow power stations and home batteries (STREAM, DELTA, RIVER, DELTA Pro, PowerStream, WAVE,
// Glacier, ...), read from the EcoFlow cloud: the devices only talk to EcoFlow's servers (only
// STREAM 5000 has Modbus TCP).
//
// Two ways in, chosen in "EcoFlow station...":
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

#include "drivers.h"
#include "ecoflow_net.h"
#include "ecoflow_worker.h"

namespace ecoflow {
namespace {
const wchar_t* kKey = L"Software\\WirelessBattery\\EcoFlow";

std::mutex g_lock;
std::unique_ptr<EcoWorker> g_worker;
DriverSettings g_settings;
bool g_loaded = false;
void (*g_callback)() = nullptr;
int g_lastPercent = -2, g_lastState = -2;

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
ChargeDebounce g_charge;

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

// Pokes the app when something it shows changed (not on every MQTT message).
void OnWorkerChange() {
    EcoStatus s;
    void (*cb)() = nullptr;
    {
        std::lock_guard<std::mutex> g(g_lock);
        if (!g_worker) return;
        s = g_worker->Status();
        if (s.percent == g_lastPercent && s.ChargeState() == g_lastState) return;
        g_lastPercent = s.percent;
        g_lastState = s.ChargeState();
        cb = g_callback;
    }
    if (cb) cb();
}

// Must hold g_lock. A worker that has to go is handed back, to be stopped after the lock is
// released (its thread may be waiting for g_lock in OnWorkerChange).
[[nodiscard]] std::unique_ptr<EcoWorker> ApplyLocked() {
    if (!g_settings.eco.Complete()) return std::move(g_worker);
    if (!g_worker) {
        g_worker = std::make_unique<EcoWorker>();
        g_worker->Start(OnWorkerChange);
    }
    g_worker->SetLogFile(g_settings.log ? LogPath() : L"");
    g_worker->SetConfig(g_settings.eco);
    return nullptr;
}

std::wstring ModelName(const std::string& serial) {
    std::string model = ecoflow::ModelFromSerial(serial);
    return model.empty() ? L"EcoFlow" : L"EcoFlow " + ecoflow::Utf8ToWide(model);
}

std::wstring Minutes(int m) {
    return m >= 60 ? std::to_wstring(m / 60) + L" h " + std::to_wstring(m % 60) + L" min" : std::to_wstring(m) + L" min";
}
}  // namespace

std::wstring LogPath() {
    wchar_t appdata[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring dir = std::wstring(appdata) + L"\\WirelessBattery";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\ecoflow.log";
}

DriverSettings LoadDriverSettings() {
    DriverSettings s;
    s.eco.apiHost.clear();  // automatic
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return s;
    s.eco.mode = ReadDword(k, L"Mode") == 1 ? EcoAuthMode::Developer : EcoAuthMode::Account;
    s.eco.email = ReadStr(k, L"Email");
    s.eco.password = DpapiUnprotect(ReadBin(k, L"Password"));
    s.eco.accessKey = ReadStr(k, L"AccessKey");
    s.eco.secretKey = DpapiUnprotect(ReadBin(k, L"SecretKey"));
    s.eco.serial = ReadStr(k, L"Serial");
    s.eco.apiHost = ReadStr(k, L"ApiHost");
    s.log = ReadDword(k, L"Log") != 0;
    RegCloseKey(k);
    return s;
}

void SaveDriverSettings(const DriverSettings& s) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        WriteDword(k, L"Mode", s.eco.mode == EcoAuthMode::Developer ? 1 : 0);
        WriteStr(k, L"Email", s.eco.email);
        WriteBin(k, L"Password", DpapiProtect(s.eco.password));
        WriteStr(k, L"AccessKey", s.eco.accessKey);
        WriteBin(k, L"SecretKey", DpapiProtect(s.eco.secretKey));
        WriteStr(k, L"Serial", s.eco.serial);
        WriteStr(k, L"ApiHost", s.eco.apiHost);
        WriteDword(k, L"Log", s.log ? 1 : 0);
        RegCloseKey(k);
    }
    std::unique_ptr<EcoWorker> old;
    {
        std::lock_guard<std::mutex> g(g_lock);
        g_settings = s;
        g_loaded = true;
        g_lastPercent = g_lastState = -2;
        g_charge = ChargeDebounce();
        old = ApplyLocked();
    }
    if (old) old->Stop();
}

void SetChangeCallback(void (*callback)()) {
    std::lock_guard<std::mutex> g(g_lock);
    g_callback = callback;
}

void Shutdown() {
    std::unique_ptr<EcoWorker> w;
    {
        std::lock_guard<std::mutex> g(g_lock);
        w = std::move(g_worker);
    }
    if (w) w->Stop();
}

}  // namespace ecoflow

void PollEcoFlow(PollContext& ctx) {
    using namespace ecoflow;
    EcoStatus s;
    std::string serial;
    bool charging = false;
    {
        std::lock_guard<std::mutex> g(g_lock);
        if (!g_loaded) {
            g_settings = LoadDriverSettings();
            g_loaded = true;
            (void)ApplyLocked();  // nothing to stop on the first load
        }
        if (!g_worker) return;  // not configured
        s = g_worker->Status();
        serial = g_settings.eco.serial;
        if (s.percent >= 0) charging = g_charge.Update(s.Charging(), time(nullptr));
    }
    DeviceStatus d;
    d.key = L"ecoflow:" + ecoflow::Utf8ToWide(serial);
    d.name = ModelName(serial);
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
