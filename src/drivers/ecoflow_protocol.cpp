// Shared with the EcoFlowTray companion app; keep both copies in sync.
#include "ecoflow_protocol.h"

#include <cmath>
#include <cstdio>
#include <vector>

#include "ecoflow_json.h"
#include "ecoflow_pb.h"
#include "ecoflow_sha256.h"

namespace ecoflow {

std::string Base64(const std::string &in) {
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
    }
    if (i + 1 == in.size()) {
        unsigned v = (unsigned char)in[i] << 16;
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8;
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += '=';
    }
    return out;
}

bool CheckEcoResponse(const Json &root, std::string &err) {
    if (root.type != Json::Object) { err = "Unexpected reply from EcoFlow"; return false; }
    std::string code = root.GetString("code", "0");
    std::string msg = root.GetString("message");
    if (code == "0") return true;
    err = msg.empty() ? "EcoFlow error " + code : msg + " (code " + code + ")";
    return false;
}

// ---------------------------------------------------------------- Account

std::string LoginBody(const std::string &email, const std::string &password) {
    return "{\"email\":" + JsonEscape(email) + ",\"password\":" + JsonEscape(Base64(password)) +
           ",\"scene\":\"IOT_APP\",\"userType\":\"ECOFLOW\"}";
}

bool ParseLogin(const std::string &body, EcoLogin &out, std::string &err) {
    Json root;
    if (!root.Parse(body)) { err = "EcoFlow login: reply is not JSON"; return false; }
    if (!CheckEcoResponse(root, err)) return false;
    const Json *data = root.Get("data");
    const Json *user = data ? data->Get("user") : nullptr;
    out.token = data ? data->GetString("token") : "";
    out.userId = user ? user->GetString("userId") : "";
    if (out.token.empty() || out.userId.empty()) { err = "EcoFlow login: no token in reply"; return false; }
    return true;
}

bool ParseCertification(const std::string &body, EcoMqttCreds &out, std::string &err) {
    Json root;
    if (!root.Parse(body)) { err = "EcoFlow MQTT credentials: reply is not JSON"; return false; }
    if (!CheckEcoResponse(root, err)) return false;
    const Json *d = root.Get("data");
    if (!d) { err = "EcoFlow MQTT credentials: no data"; return false; }
    out.host = d->GetString("url");
    out.user = d->GetString("certificateAccount");
    out.password = d->GetString("certificatePassword");
    double port = 8883;
    d->GetNumber("port", port);
    out.port = (int)port;
    if (out.host.empty() || out.user.empty()) { err = "EcoFlow MQTT credentials incomplete"; return false; }
    return true;
}

std::string MqttClientId(const std::string &userId, const std::string &randomHex32) {
    std::string up;
    for (char c : randomHex32) up += (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    return "ANDROID_" + up + "_" + userId;
}
std::string TopicProperty(const std::string &sn) { return "/app/device/property/" + sn; }
std::string TopicGet(const std::string &uid, const std::string &sn) { return "/app/" + uid + "/" + sn + "/thing/property/get"; }
std::string TopicGetReply(const std::string &uid, const std::string &sn) { return "/app/" + uid + "/" + sn + "/thing/property/get_reply"; }

std::string LatestQuotasPayload(uint32_t id) {
    return "{\"from\":\"Android\",\"id\":\"" + std::to_string(id) +
           "\",\"version\":\"1.1\",\"moduleType\":0,\"operateType\":\"latestQuotas\",\"params\":{}}";
}

// ---------------------------------------------------------------- JSON quota keys

namespace {
bool Num(const Json &p, const char *k, double &v) { return p.GetNumber(k, v); }

int CleanMinutes(double m) {
    // EcoFlow sends 5999 (and larger) for "not applicable".
    if (m < 0 || m >= 5999) return -1;
    return (int)m;
}
} // namespace

bool StatusFromQuotaJson(const Json &p, EcoStatus &out) {
    if (p.type != Json::Object) return false;
    // STREAM Pro fills cmsBattSoc; Ultra / Ultra X send 0 there and the real level in soc / bmsBattSoc.
    static const char *socKeys[] = {"cmsBattSoc", "soc", "bmsBattSoc", "f32ShowSoc", "bms_bmsStatus.soc",
                                    "pd.soc", "bmsMaster.soc"};
    bool seen = false;
    double best = -1;
    for (const char *k : socKeys) {
        double v;
        if (!Num(p, k, v) || v < 0 || v > 100) continue;
        seen = true;
        if (v > 0) { best = v; break; }
        if (best < 0) best = v;
    }
    if (!seen) return false;
    out.percent = (int)std::lround(best);
    double precise;
    if (Num(p, "f32ShowSoc", precise) && precise > 0 && precise <= 100) out.precisePercent = (float)precise;
    else if (best > 0 && best != std::floor(best)) out.precisePercent = (float)best;

    double st;
    if (Num(p, "cmsChgDsgState", st) || Num(p, "bmsChgDsgState", st)) out.chargeState = (int)st;
    double w;
    if (Num(p, "powGetBpCms", w)) { out.batteryWatts = (float)w; out.hasWatts = true; }
    double m;
    if (out.chargeState == 2 && (Num(p, "cmsChgRemTime", m) || Num(p, "bmsChgRemTime", m))) out.remainMinutes = CleanMinutes(m);
    if (out.chargeState == 1 && (Num(p, "cmsDsgRemTime", m) || Num(p, "bmsDsgRemTime", m))) out.remainMinutes = CleanMinutes(m);
    return true;
}

// ---------------------------------------------------------------- protobuf (STREAM)

namespace {
void Hex(std::string &o, const unsigned char *p, size_t n, size_t max = 48) {
    char b[4];
    for (size_t i = 0; i < n && i < max; ++i) { snprintf(b, sizeof b, "%02x", p[i]); o += b; }
    if (n > max) o += "...";
}

bool Printable(const PbField &f) {
    if (f.len == 0) return false;
    for (size_t i = 0; i < f.len; ++i)
        if (f.data[i] < 0x20 || f.data[i] > 0x7E) return false;
    return true;
}

void Dump(std::string &o, const PbField &msg, int depth) {
    PbReader r(msg);
    PbField f;
    while (r.Next(f)) {
        o += std::string(depth * 2, ' ') + std::to_string(f.num) + ": ";
        char b[64];
        switch (f.wire) {
        case 0: snprintf(b, sizeof b, "%llu", (unsigned long long)f.varint); o += b; break;
        case 1: snprintf(b, sizeof b, "0x%016llx", (unsigned long long)f.fixed64); o += b; break;
        case 5: snprintf(b, sizeof b, "%g (0x%08x)", f.AsFloat(), f.fixed32); o += b; break;
        case 2:
            if (Printable(f)) { o += "\"" + f.Bytes() + "\""; break; }
            if (depth < 5 && PbLooksLikeMessage(f)) { o += "{\n"; Dump(o, f, depth + 1); o += std::string(depth * 2, ' ') + "}"; break; }
            o += "bytes "; Hex(o, f.data, f.len);
            break;
        }
        o += "\n";
    }
}

struct Header {
    std::string pdata;
    long long src = -1, encType = 0, cmdFunc = -1, cmdId = -1, seq = 0;
};

// STREAM: pdata { 1: { 1: { 518: float powGetBpCms }, 9: soc %, 13: discharge minutes, 15: float soc } }
// Layout from hassio-ecoflow-cloud stream_ac.proto (StreamACChamp_cmd21 / cmd21_2 / cmd21_3).
// Other packet types reuse field numbers 9 and 15 with other meanings, so a level is accepted only
// when the integer and the float agree.
bool DecodeStreamPdata(const std::string &pdata, EcoStatus &out) {
    PbReader top(pdata);
    PbField f;
    bool any = false;
    while (top.Next(f)) {
        if (f.num != 1 || !PbLooksLikeMessage(f)) continue;
        PbReader inner(f);
        PbField g;
        bool hasSoc = false, hasFloat = false, hasPower = false;
        uint64_t soc = 0;
        float fsoc = -1, power = 0;
        while (inner.Next(g)) {
            if (g.num == 9 && g.wire == 0) { soc = g.varint; hasSoc = true; }
            else if (g.num == 15 && g.wire == 5) { fsoc = g.AsFloat(); hasFloat = true; }
            else if (g.num == 1 && PbLooksLikeMessage(g)) {
                PbReader deep(g);
                PbField h;
                while (deep.Next(h))
                    if (h.num == 518 && h.wire == 5) { power = h.AsFloat(); hasPower = true; }
            }
        }
        bool floatOk = hasFloat && std::isfinite(fsoc) && fsoc >= 0 && fsoc <= 100.5f;
        if (hasSoc && soc <= 100 && floatOk && std::fabs(fsoc - (float)soc) <= 1.5f) {
            out.percent = (int)soc;
            out.precisePercent = fsoc;
            any = true;
        } else if (!hasSoc && floatOk && hasPower) {
            out.percent = (int)std::lround(fsoc);
            out.precisePercent = fsoc;
            any = true;
        }
        if (hasPower && std::isfinite(power) && std::fabs(power) < 100000) {
            out.batteryWatts = power;
            out.hasWatts = true;
            any = true;
        }
    }
    return any;
}
} // namespace

bool DecodeMqttPayload(const std::string &payload, EcoStatus &out, std::string *trace) {
    if (!payload.empty() && payload[0] == '{') {
        Json root;
        if (!root.Parse(payload)) {
            if (trace) *trace += "JSON (unparsable): " + payload.substr(0, 300) + "\n";
            return false;
        }
        if (trace) *trace += "JSON: " + payload.substr(0, 2000) + "\n";
        const Json *data = root.Get("data");
        const Json *candidates[] = {root.Get("params"), data ? data->Get("quotaMap") : nullptr, data, &root};
        for (const Json *c : candidates)
            if (c && StatusFromQuotaJson(*c, out)) return true;
        return false;
    }

    bool any = false;
    PbReader top(payload);
    PbField f;
    while (top.Next(f)) {
        if (f.num != 1 || f.wire != 2) continue;
        Header h;
        PbReader hr(f);
        PbField x;
        while (hr.Next(x)) {
            switch (x.num) {
            case 1: if (x.wire == 2) h.pdata = x.Bytes(); break;
            case 2: h.src = (long long)x.varint; break;
            case 6: h.encType = (long long)x.varint; break;
            case 8: h.cmdFunc = (long long)x.varint; break;
            case 9: h.cmdId = (long long)x.varint; break;
            case 14: h.seq = (long long)x.varint; break;
            }
        }
        if (h.encType == 1 && h.src != 32)
            for (char &c : h.pdata) c = (char)(c ^ (h.seq & 0xFF));
        EcoStatus part;
        bool got = DecodeStreamPdata(h.pdata, part);
        if (trace) {
            char b[128];
            snprintf(b, sizeof b, "frame src=%lld func=%lld id=%lld enc=%lld len=%zu%s\n", h.src, h.cmdFunc, h.cmdId,
                     h.encType, h.pdata.size(), got ? " [battery]" : "");
            *trace += b;
            PbField pf;
            pf.wire = 2;
            pf.data = (const unsigned char *)h.pdata.data();
            pf.len = h.pdata.size();
            if (PbLooksLikeMessage(pf)) Dump(*trace, pf, 1);
            else { *trace += "  bytes "; Hex(*trace, pf.data, pf.len, 200); *trace += "\n"; }
        }
        if (got) { MergeStatus(out, part); any = true; }
    }
    if (trace && top.Bad()) *trace += "(not a protobuf frame)\n";
    return any;
}

// ---------------------------------------------------------------- Developer API

std::string OpenApiSignString(const std::map<std::string, std::string> &params, const std::string &accessKey,
                              const std::string &nonce, const std::string &timestampMs) {
    std::string s;
    for (const auto &kv : params) { // std::map is already sorted by key
        if (!s.empty()) s += "&";
        s += kv.first + "=" + kv.second;
    }
    std::string tail = "accessKey=" + accessKey + "&nonce=" + nonce + "&timestamp=" + timestampMs;
    return s.empty() ? tail : s + "&" + tail;
}

std::string OpenApiSign(const std::string &secretKey, const std::string &signString) {
    return ToHexLower(HmacSha256(secretKey, signString));
}

bool ParseOpenQuota(const std::string &body, EcoStatus &out, std::string &err) {
    Json root;
    if (!root.Parse(body)) { err = "EcoFlow API: reply is not JSON"; return false; }
    if (!CheckEcoResponse(root, err)) return false;
    const Json *data = root.Get("data");
    if (!data || !StatusFromQuotaJson(*data, out)) { err = "EcoFlow API: no battery level in reply"; return false; }
    return true;
}

} // namespace ecoflow
