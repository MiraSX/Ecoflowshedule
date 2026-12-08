// Shared with the EcoFlowTray companion app; keep both copies in sync.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "ecoflow_net.h"

#include <winhttp.h>
#include <wincrypt.h>

#include <cstdio>

namespace ecoflow {

std::wstring Utf8ToWide(const std::string &s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring &w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::string DpapiProtect(const std::string &plain) {
    if (plain.empty()) return "";
    DATA_BLOB in{(DWORD)plain.size(), (BYTE *)plain.data()}, out{};
    if (!CryptProtectData(&in, L"EcoFlowTray", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
    std::string r((const char *)out.pbData, out.cbData);
    LocalFree(out.pbData);
    return r;
}

std::string DpapiUnprotect(const std::string &blob) {
    if (blob.empty()) return "";
    DATA_BLOB in{(DWORD)blob.size(), (BYTE *)blob.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
    std::string r((const char *)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return r;
}

static std::string WinErr(const char *what, DWORD code) {
    char b[160];
    snprintf(b, sizeof b, "%s failed (error %lu / 0x%08lx)", what, (unsigned long)code, (unsigned long)code);
    return b;
}

// ------------------------------------------------------------------ HTTPS

HttpResult HttpsRequest(const std::wstring &method, const std::string &host, const std::string &pathAndQuery,
                        const std::wstring &headers, const std::string &body, DWORD timeoutMs) {
    HttpResult r;
    HINTERNET ses = WinHttpOpen(L"EcoFlowTray/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) // Windows 7 / 8 have no automatic proxy mode
        ses = WinHttpOpen(L"EcoFlowTray/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                          WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { r.error = WinErr("WinHttpOpen", GetLastError()); return r; }
    WinHttpSetTimeouts(ses, (int)timeoutMs, (int)timeoutMs, (int)timeoutMs, (int)timeoutMs);
    HINTERNET con = WinHttpConnect(ses, Utf8ToWide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, method.c_str(), Utf8ToWide(pathAndQuery).c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                        : nullptr;
    if (!req) {
        r.error = WinErr("WinHttpOpenRequest", GetLastError());
    } else if (!WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                   headers.empty() ? 0 : (DWORD)-1L, body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
                                   (DWORD)body.size(), (DWORD)body.size(), 0) ||
               !WinHttpReceiveResponse(req, nullptr)) {
        DWORD e = GetLastError();
        r.error = e == ERROR_WINHTTP_NAME_NOT_RESOLVED || e == ERROR_WINHTTP_CANNOT_CONNECT
                      ? "No connection to " + host + " (no internet?)"
                      : WinErr(("HTTPS request to " + host).c_str(), e);
    } else {
        DWORD st = 0, len = sizeof st;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &st, &len, WINHTTP_NO_HEADER_INDEX);
        r.status = st;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(req, &chunk[0], avail, &got) || got == 0) break;
            r.body.append(chunk.data(), got);
            if (r.body.size() > (8u << 20)) break;
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return r;
}

// ------------------------------------------------------------------ TLS (Schannel)

namespace {
const DWORD kIscFlags = ISC_REQ_USE_SUPPLIED_CREDS | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_CONFIDENTIALITY |
                        ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT | ISC_REQ_STREAM;

bool WaitReadable(SOCKET s, int timeoutMs) {
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(s, &rs);
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    return select(0, &rs, nullptr, nullptr, &tv) > 0;
}

bool SendRaw(SOCKET s, const char *p, int n) {
    while (n > 0) {
        int k = send(s, p, n, 0);
        if (k <= 0) return false;
        p += k;
        n -= k;
    }
    return true;
}

// Appends whatever arrives within timeoutMs; false on timeout, close or error.
bool RecvRaw(SOCKET s, std::string &into, int timeoutMs) {
    if (!WaitReadable(s, timeoutMs)) return false;
    char buf[16384];
    int k = recv(s, buf, sizeof buf, 0);
    if (k <= 0) return false;
    into.append(buf, k);
    return true;
}
} // namespace

static std::wstring g_tlsHost; // set per connection, used again for TLS 1.3 post-handshake messages

TlsSocket::TlsSocket() {
    static bool wsa = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
    (void)wsa;
}

TlsSocket::~TlsSocket() { Close(); }

void TlsSocket::Close() {
    if (haveCtx_) { DeleteSecurityContext(&ctx_); haveCtx_ = false; }
    if (haveCred_) { FreeCredentialsHandle(&cred_); haveCred_ = false; }
    if (sock_ != kNoSocket) { closesocket((SOCKET)sock_); sock_ = kNoSocket; }
    incoming_.clear();
    plain_.clear();
}

bool TlsSocket::Connect(const std::string &host, int port, std::string &err) {
    Close();
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
        err = "Cannot resolve " + host + " (no internet?)";
        return false;
    }
    for (addrinfo *a = res; a; a = a->ai_next) {
        SOCKET s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        // connect with a timeout
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        connect(s, a->ai_addr, (int)a->ai_addrlen);
        fd_set ws, es;
        FD_ZERO(&ws); FD_SET(s, &ws);
        FD_ZERO(&es); FD_SET(s, &es);
        timeval tv{15, 0};
        bool ok = select(0, nullptr, &ws, &es, &tv) > 0 && FD_ISSET(s, &ws);
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        if (ok) { sock_ = (UINT_PTR)s; break; }
        closesocket(s);
    }
    freeaddrinfo(res);
    if (sock_ == kNoSocket) { err = "Cannot connect to " + host + ":" + std::to_string(port); return false; }

    SCHANNEL_CRED sc{};
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.dwFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_AUTO_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS;
    SECURITY_STATUS st = AcquireCredentialsHandleW(nullptr, (LPWSTR)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, nullptr, &sc,
                                                   nullptr, nullptr, &cred_, nullptr);
    if (st != SEC_E_OK) { err = WinErr("AcquireCredentialsHandle", st); Close(); return false; }
    haveCred_ = true;
    g_tlsHost = Utf8ToWide(host);
    if (!Handshake(g_tlsHost, err)) { Close(); return false; }
    QueryContextAttributesW(&ctx_, SECPKG_ATTR_STREAM_SIZES, &sizes_);
    return true;
}

// Runs the handshake loop. With an existing context (TLS 1.3 post-handshake / renegotiation),
// incoming_ holds the token to start from.
bool TlsSocket::Handshake(const std::wstring &host, std::string &err) {
    std::string in;
    bool first = !haveCtx_;
    if (!first) { in.swap(incoming_); }
    for (;;) {
        SecBuffer inBufs[2] = {{(ULONG)in.size(), SECBUFFER_TOKEN, in.empty() ? nullptr : &in[0]},
                               {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc inDesc = {SECBUFFER_VERSION, 2, inBufs};
        SecBuffer outBuf = {0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc outDesc = {SECBUFFER_VERSION, 1, &outBuf};
        DWORD outFlags = 0;
        SECURITY_STATUS st = InitializeSecurityContextW(&cred_, first ? nullptr : &ctx_, (SEC_WCHAR *)host.c_str(), kIscFlags,
                                                        0, 0, first ? nullptr : &inDesc, 0, first ? &ctx_ : nullptr,
                                                        &outDesc, &outFlags, nullptr);
        if (first && (st == SEC_I_CONTINUE_NEEDED || st == SEC_E_OK || st == SEC_I_INCOMPLETE_CREDENTIALS)) haveCtx_ = true;
        first = false;

        if (outBuf.cbBuffer && outBuf.pvBuffer) {
            bool sent = SendRaw((SOCKET)sock_, (const char *)outBuf.pvBuffer, (int)outBuf.cbBuffer);
            FreeContextBuffer(outBuf.pvBuffer);
            if (!sent) { err = "TLS: connection lost during handshake"; return false; }
        }
        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            if (!RecvRaw((SOCKET)sock_, in, 15000)) { err = "TLS: server stopped answering"; return false; }
            continue;
        }
        std::string extra;
        if (inBufs[1].BufferType == SECBUFFER_EXTRA && inBufs[1].cbBuffer <= in.size())
            extra = in.substr(in.size() - inBufs[1].cbBuffer);
        if (st == SEC_E_OK) {
            incoming_ = extra + incoming_;
            return true;
        }
        if (st == SEC_I_CONTINUE_NEEDED || st == SEC_I_INCOMPLETE_CREDENTIALS) {
            in = extra;
            if (in.empty() && !RecvRaw((SOCKET)sock_, in, 15000)) { err = "TLS: server stopped answering"; return false; }
            continue;
        }
        if (st == (SECURITY_STATUS)SEC_E_UNTRUSTED_ROOT || st == (SECURITY_STATUS)SEC_E_CERT_EXPIRED ||
            st == (SECURITY_STATUS)SEC_E_WRONG_PRINCIPAL)
            err = WinErr("TLS certificate check", st);
        else
            err = WinErr("TLS handshake", st);
        return false;
    }
}

bool TlsSocket::SendAll(const std::string &data) {
    if (sock_ == kNoSocket) return false;
    size_t off = 0;
    std::string buf;
    while (off < data.size()) {
        ULONG n = (ULONG)std::min<size_t>(data.size() - off, sizes_.cbMaximumMessage ? sizes_.cbMaximumMessage : 16384);
        buf.assign(sizes_.cbHeader + n + sizes_.cbTrailer, '\0');
        memcpy(&buf[sizes_.cbHeader], data.data() + off, n);
        SecBuffer b[4] = {{sizes_.cbHeader, SECBUFFER_STREAM_HEADER, &buf[0]},
                          {n, SECBUFFER_DATA, &buf[sizes_.cbHeader]},
                          {sizes_.cbTrailer, SECBUFFER_STREAM_TRAILER, &buf[sizes_.cbHeader + n]},
                          {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc d = {SECBUFFER_VERSION, 4, b};
        if (EncryptMessage(&ctx_, 0, &d, 0) != SEC_E_OK) return false;
        if (!SendRaw((SOCKET)sock_, buf.data(), (int)(b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer))) return false;
        off += n;
    }
    return true;
}

int TlsSocket::Recv(char *out, int n, int timeoutMs) {
    if (sock_ == kNoSocket) return -1;
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeoutMs;
    while (plain_.empty()) {
        if (!incoming_.empty()) {
            SecBuffer b[4] = {{(ULONG)incoming_.size(), SECBUFFER_DATA, &incoming_[0]},
                              {0, SECBUFFER_EMPTY, nullptr},
                              {0, SECBUFFER_EMPTY, nullptr},
                              {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc d = {SECBUFFER_VERSION, 4, b};
            SECURITY_STATUS st = DecryptMessage(&ctx_, &d, 0, nullptr);
            if (st == SEC_E_OK || st == SEC_I_RENEGOTIATE) {
                std::string extra;
                for (auto &x : b) {
                    if (x.BufferType == SECBUFFER_DATA && x.cbBuffer) plain_.append((const char *)x.pvBuffer, x.cbBuffer);
                    if (x.BufferType == SECBUFFER_EXTRA && x.cbBuffer) extra.assign((const char *)x.pvBuffer, x.cbBuffer);
                }
                incoming_ = extra;
                if (st == SEC_I_RENEGOTIATE) { // TLS 1.3 session ticket / key update
                    std::string err;
                    if (!Handshake(g_tlsHost, err)) { Close(); return -1; }
                }
                continue;
            }
            if (st == SEC_I_CONTEXT_EXPIRED) { Close(); return -1; }
            if (st != SEC_E_INCOMPLETE_MESSAGE) { Close(); return -1; }
        }
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) return 0;
        int left = (int)(deadline - now);
        if (!WaitReadable((SOCKET)sock_, left)) return 0;
        char buf[16384];
        int k = recv((SOCKET)sock_, buf, sizeof buf, 0);
        if (k <= 0) { Close(); return -1; }
        incoming_.append(buf, k);
    }
    int k = (int)std::min<size_t>(plain_.size(), (size_t)n);
    memcpy(out, plain_.data(), k);
    plain_.erase(0, k);
    return k;
}

// ------------------------------------------------------------------ MQTT 3.1.1

namespace {
std::string Str16(const std::string &s) {
    std::string o;
    o += (char)(s.size() >> 8);
    o += (char)(s.size() & 0xFF);
    return o + s;
}
std::string RemainingLength(size_t n) {
    std::string o;
    do {
        unsigned char b = n % 128;
        n /= 128;
        if (n) b |= 0x80;
        o += (char)b;
    } while (n);
    return o;
}
} // namespace

bool MqttClient::SendPacket(unsigned char type, const std::string &body) {
    std::string p;
    p += (char)type;
    p += RemainingLength(body.size());
    p += body;
    if (!tls_.SendAll(p)) return false;
    lastSend_ = GetTickCount64();
    return true;
}

bool MqttClient::ReadPacket(int timeoutMs, unsigned char &type, std::string &body, bool &timedOut, std::string &err) {
    timedOut = false;
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeoutMs;
    for (;;) {
        if (rx_.size() >= 2) {
            size_t len = 0, mul = 1, i = 1;
            bool complete = false;
            for (; i < rx_.size() && i <= 4; ++i) {
                unsigned char b = (unsigned char)rx_[i];
                len += (b & 0x7F) * mul;
                mul *= 128;
                if (!(b & 0x80)) { complete = true; break; }
            }
            if (!complete && i > 4) { err = "MQTT: bad packet"; return false; }
            if (complete && rx_.size() >= i + 1 + len) {
                type = (unsigned char)rx_[0];
                body = rx_.substr(i + 1, len);
                rx_.erase(0, i + 1 + len);
                lastRecv_ = GetTickCount64();
                return true;
            }
        }
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) { timedOut = true; return true; }
        char buf[8192];
        int k = tls_.Recv(buf, sizeof buf, (int)(deadline - now));
        if (k < 0) { err = "MQTT: connection closed"; return false; }
        if (k == 0) { timedOut = true; return true; }
        rx_.append(buf, k);
    }
}

bool MqttClient::Connect(const std::string &host, int port, const std::string &clientId, const std::string &user,
                         const std::string &pass, int keepAliveSec, std::string &err) {
    Disconnect();
    keepAlive_ = keepAliveSec;
    if (!tls_.Connect(host, port, err)) return false;
    std::string b = Str16("MQTT");
    b += (char)4;                      // protocol level 3.1.1
    b += (char)(0x80 | 0x40 | 0x02);   // user, password, clean session
    b += (char)(keepAliveSec >> 8);
    b += (char)(keepAliveSec & 0xFF);
    b += Str16(clientId) + Str16(user) + Str16(pass);
    if (!SendPacket(0x10, b)) { err = "MQTT: send failed"; Disconnect(); return false; }
    unsigned char type;
    std::string body;
    bool to;
    if (!ReadPacket(15000, type, body, to, err)) { Disconnect(); return false; }
    if (to || (type & 0xF0) != 0x20 || body.size() < 2) { err = "MQTT: no answer from broker"; Disconnect(); return false; }
    int rc = (unsigned char)body[1];
    if (rc != 0) {
        static const char *names[] = {"", "unacceptable protocol", "client id rejected", "server unavailable",
                                      "bad user name or password", "not authorized"};
        err = std::string("MQTT login refused: ") + (rc < 6 ? names[rc] : "code " + std::to_string(rc));
        Disconnect();
        return false;
    }
    lastRecv_ = GetTickCount64();
    return true;
}

bool MqttClient::Subscribe(const std::vector<std::string> &topics, std::string &err) {
    unsigned short id = nextId_++;
    if (!nextId_) nextId_ = 1;
    std::string b;
    b += (char)(id >> 8);
    b += (char)(id & 0xFF);
    for (const auto &t : topics) { b += Str16(t); b += (char)1; }
    if (!SendPacket(0x82, b)) { err = "MQTT: subscribe failed"; return false; }
    return true; // SUBACK is consumed by Poll
}

bool MqttClient::Publish(const std::string &topic, const std::string &payload) {
    return SendPacket(0x30, Str16(topic) + payload); // QoS 0
}

bool MqttClient::Poll(int timeoutMs, std::vector<Message> &out, std::string &err) {
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeoutMs;
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now - lastSend_ >= (ULONGLONG)keepAlive_ * 1000 / 2 && !SendPacket(0xC0, "")) {
            err = "MQTT: connection lost";
            return false;
        }
        if (now - lastRecv_ > (ULONGLONG)keepAlive_ * 1500 + 5000) { err = "MQTT: broker stopped answering"; return false; }
        if (now >= deadline) return true;
        int slice = (int)std::min<ULONGLONG>(deadline - now, 1000);
        unsigned char type;
        std::string body;
        bool to;
        if (!ReadPacket(slice, type, body, to, err)) return false;
        if (to) continue;
        if ((type & 0xF0) == 0x30) {
            int qos = (type >> 1) & 3;
            if (body.size() < 2) continue;
            size_t tl = ((unsigned char)body[0] << 8) | (unsigned char)body[1];
            if (body.size() < 2 + tl) continue;
            Message m;
            m.topic = body.substr(2, tl);
            size_t p = 2 + tl;
            if (qos > 0) {
                if (body.size() < p + 2) continue;
                std::string id = body.substr(p, 2);
                p += 2;
                SendPacket(qos == 1 ? 0x40 : 0x50, id); // PUBACK / PUBREC
            }
            m.payload = body.substr(p);
            out.push_back(std::move(m));
        } else if ((type & 0xF0) == 0x60) { // PUBREL (QoS 2) -> PUBCOMP
            SendPacket(0x70, body.substr(0, 2));
        }
        if (!out.empty()) return true;
    }
}

void MqttClient::Disconnect() {
    if (tls_.IsOpen()) SendPacket(0xE0, "");
    tls_.Close();
    rx_.clear();
}

} // namespace ecoflow
