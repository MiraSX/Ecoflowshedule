// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// Windows networking for the EcoFlow client: HTTPS via WinHTTP, a TLS socket via Schannel and a
// small MQTT 3.1.1 client on top of it. No third-party libraries.
#include <windows.h>
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>

#include <string>
#include <vector>

namespace ecoflow {

std::wstring Utf8ToWide(const std::string &s);
std::string WideToUtf8(const std::wstring &s);

// DPAPI: only this Windows user can decrypt (for stored passwords and keys).
std::string DpapiProtect(const std::string &plain);
std::string DpapiUnprotect(const std::string &blob);

struct HttpResult {
    DWORD status = 0;
    std::string body;
    std::string error; // transport problem, empty when a reply arrived
};

// headers: "Name: value\r\n" lines. body may be empty.
HttpResult HttpsRequest(const std::wstring &method, const std::string &host, const std::string &pathAndQuery,
                        const std::wstring &headers, const std::string &body, DWORD timeoutMs = 15000);

class TlsSocket {
public:
    TlsSocket();
    ~TlsSocket();
    bool Connect(const std::string &host, int port, std::string &err);
    bool SendAll(const std::string &data);
    // Reads up to n bytes; waits at most timeoutMs. Returns >0 bytes, 0 on timeout, -1 on error/close.
    int Recv(char *buf, int n, int timeoutMs);
    void Close();
    bool IsOpen() const { return sock_ != kNoSocket; }

private:
    bool Handshake(const std::wstring &host, std::string &err);
    UINT_PTR sock_ = kNoSocket; // a SOCKET (kept as UINT_PTR so this header needs no winsock2.h)
    static constexpr UINT_PTR kNoSocket = ~(UINT_PTR)0;
    CredHandle cred_{};
    CtxtHandle ctx_{};
    bool haveCred_ = false, haveCtx_ = false;
    SecPkgContext_StreamSizes sizes_{};
    std::string incoming_; // encrypted bytes not yet decrypted
    std::string plain_;    // decrypted bytes not yet returned
};

class MqttClient {
public:
    struct Message { std::string topic, payload; };

    bool Connect(const std::string &host, int port, const std::string &clientId, const std::string &user,
                 const std::string &pass, int keepAliveSec, std::string &err);
    bool Subscribe(const std::vector<std::string> &topics, std::string &err);
    bool Publish(const std::string &topic, const std::string &payload);
    // Waits up to timeoutMs for traffic, answers pings / QoS 1 acks and returns received messages.
    // Returns false when the connection is gone.
    bool Poll(int timeoutMs, std::vector<Message> &out, std::string &err);
    void Disconnect();
    bool IsConnected() const { return tls_.IsOpen(); }

private:
    bool ReadPacket(int timeoutMs, unsigned char &type, std::string &body, bool &timedOut, std::string &err);
    bool SendPacket(unsigned char type, const std::string &body);
    TlsSocket tls_;
    std::string rx_;
    int keepAlive_ = 30;
    ULONGLONG lastSend_ = 0, lastRecv_ = 0;
    unsigned short nextId_ = 1;
};

} // namespace ecoflow
