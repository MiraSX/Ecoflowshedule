// Shared with the EcoFlowTray companion app; keep both copies in sync.
#include "ecoflow_worker.h"

#include <bcrypt.h>

#include <cstdio>
#include <ctime>
#include <vector>

#include "ecoflow_net.h"

namespace ecoflow {

namespace {
std::string RandomHex(int bytes) {
    std::vector<unsigned char> b(bytes);
    BCryptGenRandom(nullptr, b.data(), (ULONG)b.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static const char *d = "0123456789abcdef";
    std::string s;
    for (unsigned char c : b) { s += d[c >> 4]; s += d[c & 15]; }
    return s;
}

uint32_t RandomU32() {
    uint32_t v = 0;
    BCryptGenRandom(nullptr, (PUCHAR)&v, sizeof v, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return v;
}

int64_t UnixMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u{{ft.dwLowDateTime, ft.dwHighDateTime}};
    return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

std::vector<std::string> Hosts(const EcoConfig &cfg, const std::string &working) {
    if (!cfg.apiHost.empty()) return {cfg.apiHost};
    std::vector<std::string> h{"api.ecoflow.com", "api-e.ecoflow.com"};
    if (working == h[1]) std::swap(h[0], h[1]);
    return h;
}

std::string ShortBody(const std::string &b) { return b.size() > 300 ? b.substr(0, 300) + "..." : b; }
} // namespace

void EcoWorker::Start(Notify notify) {
    notify_ = std::move(notify);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void EcoWorker::Stop() {
    if (!thread_.joinable()) return;
    stop_ = true;
    SetEvent(wake_);
    thread_.join();
    CloseHandle(wake_);
    wake_ = nullptr;
}

void EcoWorker::SetConfig(const EcoConfig &cfg) {
    {
        std::lock_guard<std::mutex> l(mu_);
        cfg_ = cfg;
        status_ = EcoStatus();
    }
    ++gen_;
    if (wake_) SetEvent(wake_);
}

void EcoWorker::RefreshNow() {
    refresh_ = true;
    if (wake_) SetEvent(wake_);
}

void EcoWorker::SetLogFile(const std::wstring &path) {
    std::lock_guard<std::mutex> l(mu_);
    logPath_ = path;
}

EcoStatus EcoWorker::Status() {
    std::lock_guard<std::mutex> l(mu_);
    return status_;
}

bool EcoWorker::WaitWake(DWORD ms) { return WaitForSingleObject(wake_, ms) == WAIT_OBJECT_0; }

void EcoWorker::Publish(const EcoStatus &partial) {
    {
        std::lock_guard<std::mutex> l(mu_);
        MergeStatus(status_, partial);
        status_.updatedUnix = (int64_t)time(nullptr);
        status_.error.clear();
    }
    if (notify_) notify_();
}

void EcoWorker::SetError(const std::string &err) {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (status_.error == err) return;
        status_.error = err;
    }
    Log("error: " + err);
    if (notify_) notify_();
}

void EcoWorker::Log(const std::string &line) {
    std::wstring path;
    {
        std::lock_guard<std::mutex> l(mu_);
        path = logPath_;
    }
    if (path.empty()) return;
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size;
    if (GetFileSizeEx(f, &size) && size.QuadPart > (4 << 20)) { // keep the log small: start over past 4 MB
        CloseHandle(f);
        f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[40];
    snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::string s = stamp + line + "\r\n";
    DWORD w;
    WriteFile(f, s.data(), (DWORD)s.size(), &w, nullptr);
    CloseHandle(f);
}

void EcoWorker::Run() {
    DWORD backoff = 5000;
    while (!stop_) {
        unsigned gen = gen_;
        EcoConfig cfg;
        {
            std::lock_guard<std::mutex> l(mu_);
            cfg = cfg_;
        }
        if (!cfg.Complete()) {
            SetError("Not configured");
            WaitWake(INFINITE);
            continue;
        }
        std::string err;
        ULONGLONG started = GetTickCount64();
        if (cfg.mode == EcoAuthMode::Account) RunAccount(cfg, gen, err);
        else RunDeveloper(cfg, gen, err);
        connected_ = false;
        if (stop_) break;
        if (gen != gen_) { backoff = 5000; continue; }
        if (!err.empty()) SetError(err);
        if (GetTickCount64() - started > 120000) backoff = 5000; // it had been working: retry soon
        Log("retrying in " + std::to_string(backoff / 1000) + " s");
        WaitWake(backoff);
        refresh_ = false;
        backoff = std::min<DWORD>(backoff * 2, 300000);
    }
}

bool EcoWorker::RunAccount(const EcoConfig &cfg, unsigned gen, std::string &err) {
    EcoLogin login;
    std::string host;
    for (const auto &h : Hosts(cfg, workingHost_)) {
        Log("login via " + h);
        HttpResult r = HttpsRequest(L"POST", h, "/auth/login", L"lang: en_US\r\nContent-Type: application/json\r\n",
                                    LoginBody(cfg.email, cfg.password));
        if (!r.error.empty()) { err = r.error; continue; }
        if (r.status != 200) { err = "EcoFlow login: HTTP " + std::to_string(r.status); continue; }
        if (ParseLogin(r.body, login, err)) { host = h; break; }
        Log("login reply: " + ShortBody(r.body).substr(0, 120));
    }
    if (host.empty()) return false;
    workingHost_ = host;
    err.clear();
    if (Interrupted(gen)) return false;

    std::wstring auth = L"lang: en_US\r\nAuthorization: Bearer " + Utf8ToWide(login.token) +
                        L"\r\nContent-Type: application/json\r\n";
    HttpResult cr = HttpsRequest(L"GET", host, "/iot-auth/app/certification", auth, "userId=" + login.userId);
    EcoMqttCreds mq;
    if (!cr.error.empty()) { err = cr.error; return false; }
    if (cr.status != 200) { err = "EcoFlow MQTT credentials: HTTP " + std::to_string(cr.status); return false; }
    if (!ParseCertification(cr.body, mq, err)) return false;
    if (Interrupted(gen)) return false;

    MqttClient mqtt;
    Log("MQTT connect " + mq.host + ":" + std::to_string(mq.port));
    if (!mqtt.Connect(mq.host, mq.port, MqttClientId(login.userId, RandomHex(16)), mq.user, mq.password, 30, err))
        return false;
    std::vector<std::string> topics{TopicProperty(cfg.serial), TopicGetReply(login.userId, cfg.serial)};
    if (!mqtt.Subscribe(topics, err)) return false;
    connected_ = true;
    Log("MQTT connected, subscribed to " + topics[0]);

    ULONGLONG lastRequest = 0, lastData = 0;
    bool gotAny = false, warned = false;
    ULONGLONG connectedAt = GetTickCount64();
    std::string getTopic = TopicGet(login.userId, cfg.serial);
    while (!Interrupted(gen)) {
        ULONGLONG now = GetTickCount64();
        bool want = refresh_.exchange(false) || lastRequest == 0 ||
                    (now - lastData > 60000 && now - lastRequest > 60000) || now - lastRequest > 600000;
        if (want) {
            // Older models answer the JSON request, newer (protobuf) ones the empty protobuf header;
            // each ignores the other, so both are sent.
            mqtt.Publish(getTopic, LatestQuotasPayload(999900000u + RandomU32() % 99999u));
            mqtt.Publish(getTopic, ProtobufGetAllPayload(1 + RandomU32() % 0x7FFFFFFE));
            lastRequest = now;
        }
        std::vector<MqttClient::Message> msgs;
        if (!mqtt.Poll(1000, msgs, err)) { mqtt.Disconnect(); return false; }
        for (const auto &m : msgs) {
            bool logging;
            {
                std::lock_guard<std::mutex> l(mu_);
                logging = !logPath_.empty();
            }
            std::string trace;
            EcoStatus part;
            bool got = DecodeMqttPayload(m.payload, part, logging ? &trace : nullptr);
            if (logging) Log("message on " + m.topic + " (" + std::to_string(m.payload.size()) + " bytes)\r\n" + trace);
            if (got) {
                lastData = GetTickCount64();
                gotAny = true;
                Publish(part);
            }
        }
        if (!warned && GetTickCount64() - connectedAt > 90000) {
            bool noLevel;
            {
                std::lock_guard<std::mutex> l(mu_);
                noLevel = status_.percent < 0;
            }
            if (!gotAny) SetError("Connected, but the station sends no data (wrong serial number?)");
            else if (noLevel) SetError("The device sends data, but no battery level (device without a battery?)");
            warned = true;
        }
        WaitForSingleObject(wake_, 0); // flags are read directly; just clear the event
    }
    mqtt.Disconnect();
    return true;
}

bool EcoWorker::RunDeveloper(const EcoConfig &cfg, unsigned gen, std::string &err) {
    while (!Interrupted(gen)) {
        bool ok = false;
        for (const auto &h : Hosts(cfg, workingHost_)) {
            std::string nonce = std::to_string(100000 + RandomU32() % 900000);
            std::string ts = std::to_string(UnixMs());
            std::map<std::string, std::string> params{{"sn", cfg.serial}};
            std::string sign = OpenApiSign(cfg.secretKey, OpenApiSignString(params, cfg.accessKey, nonce, ts));
            std::wstring hdr = L"accessKey: " + Utf8ToWide(cfg.accessKey) + L"\r\nnonce: " + Utf8ToWide(nonce) +
                               L"\r\ntimestamp: " + Utf8ToWide(ts) + L"\r\nsign: " + Utf8ToWide(sign) + L"\r\n";
            HttpResult r = HttpsRequest(L"GET", h, "/iot-open/sign/device/quota/all?sn=" + cfg.serial, hdr, "");
            if (!r.error.empty()) { err = r.error; continue; }
            if (r.status != 200) { err = "EcoFlow API: HTTP " + std::to_string(r.status); continue; }
            EcoStatus s;
            if (ParseOpenQuota(r.body, s, err)) {
                Log("quota/all via " + h + ": " + std::to_string(s.percent) + "%");
                workingHost_ = h;
                connected_ = true;
                Publish(s);
                ok = true;
                break;
            }
            Log("quota/all via " + h + " failed: " + err + " / " + ShortBody(r.body));
        }
        if (!ok) return false;
        err.clear();
        WaitWake(60000);
        refresh_ = false;
    }
    return true;
}

} // namespace ecoflow
