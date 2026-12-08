// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// Background thread that keeps an EcoStatus fresh for one EcoFlow station, using either the app
// account (MQTT, like the phone app) or Developer API keys (HTTPS polling).
#include <windows.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "ecoflow_protocol.h"

namespace ecoflow {

class EcoWorker {
public:
    using Notify = std::function<void()>; // called from the worker thread after every change

    ~EcoWorker() { Stop(); }
    void Start(Notify notify);
    void Stop();
    void SetConfig(const EcoConfig &cfg);  // restarts the connection with the new settings
    void RefreshNow();                     // ask the station for fresh values
    void SetLogFile(const std::wstring &path); // empty: no log. The log never holds passwords or keys.
    EcoStatus Status();
    bool Connected() const { return connected_; }

private:
    void Run();
    bool RunAccount(const EcoConfig &cfg, unsigned gen, std::string &err);
    bool RunDeveloper(const EcoConfig &cfg, unsigned gen, std::string &err);
    bool WaitWake(DWORD ms); // true if woken (stop, new config or refresh)
    bool Interrupted(unsigned gen) const { return stop_ || gen != gen_; }
    void Publish(const EcoStatus &partial);
    void SetError(const std::string &err);
    void Log(const std::string &line);

    std::thread thread_;
    HANDLE wake_ = nullptr;
    std::mutex mu_;
    EcoConfig cfg_;
    EcoStatus status_;
    std::wstring logPath_;
    Notify notify_;
    std::atomic<bool> stop_{false}, refresh_{false}, connected_{false};
    std::atomic<unsigned> gen_{0};
    std::string workingHost_;
};

} // namespace ecoflow
