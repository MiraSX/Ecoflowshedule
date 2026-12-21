// Shared with the EcoFlowTray companion app; keep both copies in sync.
#include "ecoflow_protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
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

// ---------------------------------------------------------------- serial number -> model

std::string ModelFromSerial(const std::string &sn) {
    // Prefixes as used by the EcoFlow app (collected in ha-ef-ble and hassio-ecoflow-cloud).
    static const struct { const char *prefix, *name; } kModels[] = {
        {"BK11", "STREAM Ultra"}, {"ES11", "STREAM Ultra"}, {"BK61", "STREAM Ultra X"}, {"BK12", "STREAM Pro"},
        {"BK31", "STREAM AC Pro"}, {"BK41", "STREAM Max"}, {"BK51", "STREAM AC"}, {"ES22", "STREAM AC 5000"},
        {"BK01", "STREAM Microinverter"}, {"BK02", "STREAM Microinverter"}, {"N011", "STREAM Microinverter"},
        {"BK21", "Smart Meter"}, {"HW51", "PowerStream"},
        {"R601", "RIVER 2"}, {"R603", "RIVER 2"}, {"R611", "RIVER 2 Max"}, {"R613", "RIVER 2 Max"},
        {"R621", "RIVER 2 Pro"}, {"R623", "RIVER 2 Pro"},
        {"R651", "RIVER 3"}, {"R653", "RIVER 3"}, {"R654", "RIVER 3"}, {"R655", "RIVER 3"},
        {"R631", "RIVER 3 Plus"}, {"R634", "RIVER 3 Plus"}, {"R635", "RIVER 3 Plus"},
        {"R331", "DELTA 2"}, {"R335", "DELTA 2"}, {"R701", "DELTA 2"}, {"R351", "DELTA 2 Max"}, {"R354", "DELTA 2 Max"},
        {"D361", "DELTA 2 Plus"}, {"D365", "DELTA 2 Plus"}, {"R511", "DELTA Pro"},
        {"P231", "DELTA 3"}, {"P321", "DELTA 3 Classic"}, {"P322", "DELTA 3 Classic"}, {"P351", "DELTA 3 Plus"},
        {"D3N1", "DELTA 3 Max"}, {"D3M1", "DELTA 3 Max Plus"}, {"D751", "DELTA 3 Ultra"}, {"D511", "DELTA 3 Ultra Plus"},
        {"MR51", "DELTA Pro 3"}, {"MR54", "DELTA Pro 3"}, {"Y711", "DELTA Pro Ultra"},
        {"KT21", "WAVE 2"}, {"AC71", "WAVE 3"}, {"HD31", "Smart Home Panel 2"},
        {"HR62", "Smart Home Panel 3"}, {"HR63", "Smart Home Panel 3"}, {"HR6C", "Smart Home Panel 3"},
        {"G371", "Smart Generator"}, {"G351", "Smart Generator 4000"},
        {"F371", "Alternator Charger"}, {"F372", "Alternator Charger"}, {"DC01", "Alternator Charger"},
        // shorter prefixes last
        {"DCA", "DELTA Pro"}, {"DCK", "DELTA Pro"}, {"DCE", "DELTA Pro"}, {"DCC", "DELTA Pro"}, {"DCU", "DELTA Pro"},
        {"DCT", "DELTA Pro"}, {"DCG", "DELTA Pro"}, {"DCS", "DELTA Pro"}, {"DCF", "DELTA Pro"}, {"DCJ", "DELTA Pro"},
        {"Z1", "DELTA Pro"},
    };
    for (const auto &m : kModels)
        if (sn.compare(0, strlen(m.prefix), m.prefix) == 0) return m.name;
    if (sn.compare(0, 2, "BK") == 0) return "STREAM";
    return "";
}

// ---------------------------------------------------------------- JSON quota keys

namespace {
bool Num(const Json &p, const char *k, double &v) { return p.GetNumber(k, v); }

int CleanMinutes(double m) {
    // EcoFlow sends 5999 (and larger) for "not applicable".
    if (m < 0 || m >= 5999) return -2;
    return (int)m;
}

bool FirstNum(const Json &p, const char *const *keys, size_t n, double &v) {
    for (size_t i = 0; i < n; ++i)
        if (Num(p, keys[i], v)) return true;
    return false;
}
} // namespace

// Rank of a battery level: 3 = the whole system as the app shows it, 1 = one battery pack.
enum { kRankPack = 1, kRankStream = 2, kRankSystem = 3 };

bool StatusFromQuotaJson(const Json &p, EcoStatus &out) {
    if (p.type != Json::Object) return false;
    // Battery level keys of all known models, the level the app shows first. STREAM Ultra sends 0 in
    // cmsBattSoc and the real level in soc, so the first non-zero value wins.
    static const struct { const char *key; int rank; } socKeys[] = {
        {"cmsBattSoc", kRankSystem},                 // STREAM, DELTA Pro 3, DELTA 3 (public API)
        {"cms_batt_soc", kRankSystem},
        {"ems.f32LcdShowSoc", kRankSystem},          // DELTA / DELTA Pro / DELTA Max / DELTA mini
        {"ems.lcdShowSoc", kRankSystem},
        {"bms_emsStatus.f32LcdShowSoc", kRankSystem},// DELTA 2 / RIVER 2 families
        {"bms_emsStatus.lcdShowSoc", kRankSystem},
        {"bms_emsStatus.f32LcdSoc", kRankSystem},    // Glacier
        {"pd.soc", kRankSystem},                     // RIVER / RIVER Pro / RIVER Max, DELTA 2 pd
        {"hs_yj751_pd_appshow_addr.soc", kRankSystem}, // DELTA Pro Ultra
        {"heartbeat.backupBatPer", kRankSystem},     // Smart Home Panel
        {"bpSoc", kRankSystem}, {"96_8.bpSoc", kRankSystem}, // PowerOcean
        {"realSoc", kRankSystem},                    // Power Kits
        {"20_1.batSoc", kRankSystem},                // PowerStream
        {"soc", kRankPack},                          // STREAM Ultra and others
        {"bmsBattSoc", kRankPack}, {"bms_batt_soc", kRankPack},
        {"bms_bmsStatus.f32ShowSoc", kRankPack}, {"bms_bmsStatus.soc", kRankPack},
        {"bmsMaster.f32ShowSoc", kRankPack}, {"bmsMaster.soc", kRankPack},
        {"inv.soc", kRankPack},                      // RIVER mini
        {"bms.soc", kRankPack},                      // WAVE 2
        {"f32ShowSoc", kRankPack},
    };
    bool any = false;
    double best = -1;
    int bestRank = 0;
    for (const auto &k : socKeys) {
        double v;
        if (!Num(p, k.key, v) || v < 0 || v > 100.5) continue;
        if (v > 0) { best = v; bestRank = k.rank; break; }
        if (best < 0) { best = v; bestRank = k.rank; }
    }
    if (best >= 0) {
        any = true;
        out.percent = (int)std::lround(std::min(best, 100.0));
        out.socRank = bestRank;
        double precise;
        if (best > 0 && best != std::floor(best)) out.precisePercent = (float)best;
        else if (Num(p, "f32ShowSoc", precise) && precise > 0 && precise <= 100 &&
                 std::fabs(precise - best) <= 1.5)
            out.precisePercent = (float)precise;
    }

    static const char *stateKeys[] = {"cmsChgDsgState", "cms_chg_dsg_state", "bmsChgDsgState", "bms_chg_dsg_state",
                                      "shp_chg_dsg_state"};
    double st;
    if (FirstNum(p, stateKeys, sizeof stateKeys / sizeof *stateKeys, st) && st >= 0 && st <= 2) {
        out.stateRaw = (int)st;
        any = true;
    }

    // Total input / output first; the AC inverter (inv.*) and battery (bms*) figures only for models
    // that send no totals (RIVER mini, Glacier, WAVE 2).
    static const struct { const char *in, *out; int rank; } wattKeys[] = {
        {"powInSumW", "powOutSumW", 3}, {"pow_in_sum_w", "pow_out_sum_w", 3}, {"pd.wattsInSum", "pd.wattsOutSum", 3},
        {"bms_bmsStatus.inWatts", "bms_bmsStatus.outWatts", 2}, {"bms.inputWatts", "bms.outputWatts", 2},
        {"inv.inputWatts", "inv.outputWatts", 1},
    };
    for (const auto &k : wattKeys) {
        double wi, wo;
        bool hi = Num(p, k.in, wi) && wi >= 0, ho = Num(p, k.out, wo) && wo >= 0;
        if (!hi && !ho) continue;
        if (hi) out.inWatts = (float)wi;
        if (ho) out.outWatts = (float)wo;
        out.wattRank = k.rank;
        any = true;
        break;
    }
    double w;
    if (Num(p, "powGetBpCms", w)) { out.batteryWatts = (float)w; out.hasWatts = true; any = true; }

    static const char *chgKeys[] = {"cmsChgRemTime", "cms_chg_rem_time", "bmsChgRemTime", "bms_chg_rem_time",
                                    "ems.chgRemainTime", "bms_emsStatus.chgRemainTime", "bms_emsStatus.chgRemain",
                                    "pd.batChgRemain"};
    static const char *dsgKeys[] = {"cmsDsgRemTime", "cms_dsg_rem_time", "bmsDsgRemTime", "bms_dsg_rem_time",
                                    "ems.dsgRemainTime", "bms_emsStatus.dsgRemainTime", "bms_emsStatus.dsgRemain",
                                    "pd.batDsgRemain", "hs_yj751_pd_appshow_addr.remainTime"};
    double m;
    if (FirstNum(p, chgKeys, sizeof chgKeys / sizeof *chgKeys, m)) { out.chgMinutes = CleanMinutes(m); any = true; }
    if (FirstNum(p, dsgKeys, sizeof dsgKeys / sizeof *dsgKeys, m)) { out.dsgMinutes = CleanMinutes(m); any = true; }
    return any;
}

// ---------------------------------------------------------------- protobuf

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

bool SocOk(float v) { return std::isfinite(v) && v >= 0 && v <= 100.5f; }

void SetSoc(EcoStatus &out, float v, int rank) {
    if (v > 100) v = 100;
    out.percent = (int)std::lround(v);
    out.precisePercent = v;
    out.socRank = rank;
}

void SetMinutes(int &dst, uint64_t v) { dst = v >= 5999 ? -2 : (int)v; }

PbField AsField(const std::string &s) {
    PbField f;
    f.wire = 2;
    f.data = (const unsigned char *)s.data();
    f.len = s.size();
    return f;
}

// cmd_func 254 / cmd_id 21: DisplayPropertyUpload of the newer models (DELTA 3 family, RIVER 3,
// DELTA Pro 3, DELTA Pro Ultra X, WAVE 3, Glacier Classic, Alternator Charger, Smart Home Panel 3).
// Field numbers are shared by all of them (hassio-ecoflow-cloud ef_delta3.proto / ef_river3.proto).
bool DecodeDisplayUpload(const std::string &pdata, EcoStatus &out) {
    PbReader r(pdata);
    PbField f;
    bool any = false;
    float cms = -1, bms = -1;
    while (r.Next(f)) {
        if (f.wire == 5) {
            float v = f.AsFloat();
            switch (f.num) {
            case 3: if (std::isfinite(v) && v >= 0 && v < 1e6f) { out.inWatts = v; out.wattRank = 3; any = true; } break;
            case 4: if (std::isfinite(v) && v >= 0 && v < 1e6f) { out.outWatts = v; out.wattRank = 3; any = true; } break;
            case 242: if (SocOk(v)) bms = v; break;
            case 262: if (SocOk(v)) cms = v; break;
            }
        } else if (f.wire == 0) {
            switch (f.num) {
            case 254: if (out.dsgMinutes == -1) SetMinutes(out.dsgMinutes, f.varint); any = true; break;
            case 255: if (out.chgMinutes == -1) SetMinutes(out.chgMinutes, f.varint); any = true; break;
            case 268: SetMinutes(out.dsgMinutes, f.varint); any = true; break;
            case 269: SetMinutes(out.chgMinutes, f.varint); any = true; break;
            case 281: if (out.stateRaw < 0 && f.varint <= 2) { out.stateRaw = (int)f.varint; any = true; } break;
            case 282: if (f.varint <= 2) { out.stateRaw = (int)f.varint; any = true; } break;
            }
        }
    }
    // A cms value of 0 next to a real pack level means "not computed yet".
    if (cms > 0 || (cms == 0 && bms <= 0)) { SetSoc(out, cms, kRankSystem); any = true; }
    else if (bms >= 0) { SetSoc(out, bms, kRankPack); any = true; }
    return any;
}

// cmd_func 32 / cmd_id 2: CMS heartbeat { 1: { 12: chg min, 13: dsg min, 15: float soc } }.
// The same frame on STREAM AC 5000 carries one pack's level, hence the middle rank.
bool DecodeCmsHeartbeat(const std::string &pdata, EcoStatus &out) {
    PbReader r(pdata);
    PbField f;
    bool any = false;
    while (r.Next(f)) {
        if (f.num != 1 || f.wire != 2 || !PbLooksLikeMessage(f)) continue;
        PbReader in(f);
        PbField g;
        while (in.Next(g)) {
            if (g.num == 15 && g.wire == 5 && SocOk(g.AsFloat())) { SetSoc(out, g.AsFloat(), kRankStream); any = true; }
        }
    }
    return any;
}

// STREAM AC 5000 runtime (cmd_id 39): { 33: SysConfig { 6: float f32ShowSoc } } - the app's level.
bool DecodeStream5000Runtime(const std::string &pdata, EcoStatus &out) {
    PbReader r(pdata);
    PbField f;
    while (r.Next(f)) {
        if (f.num != 33 || f.wire != 2 || !PbLooksLikeMessage(f)) continue;
        PbReader in(f);
        PbField g;
        while (in.Next(g))
            if (g.num == 6 && g.wire == 5 && SocOk(g.AsFloat())) { SetSoc(out, g.AsFloat(), kRankSystem); return true; }
    }
    return false;
}

// PowerStream inverter heartbeat (cmd_func 20 / cmd_id 1): 31 = battery level of the attached battery.
bool DecodePowerStreamHeartbeat(const std::string &pdata, EcoStatus &out) {
    PbReader r(pdata);
    PbField f;
    while (r.Next(f))
        if (f.num == 31 && f.wire == 0 && f.varint <= 100) { SetSoc(out, (float)f.varint, kRankSystem); return true; }
    return false;
}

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
        bool floatOk = hasFloat && SocOk(fsoc);
        if (hasSoc && soc <= 100 && floatOk && std::fabs(fsoc - (float)soc) <= 1.5f) {
            SetSoc(out, fsoc, kRankStream);
            out.percent = (int)soc;
            any = true;
        } else if (!hasSoc && floatOk && hasPower) {
            SetSoc(out, fsoc, kRankStream);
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

// STREAM puts its data in a sub-message at field 1; in DisplayPropertyUpload field 1 is a number.
bool HasNestedField1(const std::string &pdata) {
    PbReader r(pdata);
    PbField f;
    while (r.Next(f))
        if (f.num == 1) return f.wire == 2;
    return false;
}

bool DecodeFrame(const Header &h, EcoStatus &out) {
    if (h.cmdFunc == 254 && h.cmdId == 21 && !HasNestedField1(h.pdata)) return DecodeDisplayUpload(h.pdata, out);
    if (h.cmdFunc == 32 && h.cmdId == 2) return DecodeCmsHeartbeat(h.pdata, out);
    if (h.cmdId == 39 && (h.cmdFunc == 254 || h.cmdFunc == -1)) return DecodeStream5000Runtime(h.pdata, out);
    if (h.cmdFunc == 20 && h.cmdId == 1) return DecodePowerStreamHeartbeat(h.pdata, out);
    if (h.cmdFunc == 254 && (h.cmdId == 17 || h.cmdId == 18 || h.cmdId == 22)) return false; // commands, runtime
    return DecodeStreamPdata(h.pdata, out);
}
} // namespace

std::string ProtobufGetAllPayload(uint32_t seq) {
    // { 1: { 2: src 32, 3: dest 32, 14: seq, 23: "Android" } } - an empty header asks the newer
    // (protobuf) models for a full snapshot on get_reply, as the app does when a device page opens.
    auto varint = [](std::string &o, uint64_t v) {
        while (v >= 0x80) { o += (char)(v | 0x80); v >>= 7; }
        o += (char)v;
    };
    std::string h;
    h += (char)0x10; varint(h, 32);
    h += (char)0x18; varint(h, 32);
    h += (char)0x70; varint(h, seq);
    h += (char)0xBA; h += (char)0x01; varint(h, 7); h += "Android";
    std::string out;
    out += (char)0x0A;
    varint(out, h.size());
    return out + h;
}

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
        bool got = DecodeFrame(h, part);
        if (trace) {
            char b[160];
            snprintf(b, sizeof b, "frame src=%lld func=%lld id=%lld enc=%lld len=%zu%s\n", h.src, h.cmdFunc, h.cmdId,
                     h.encType, h.pdata.size(), got ? (part.percent >= 0 ? " [battery]" : " [power]") : "");
            *trace += b;
            PbField pf = AsField(h.pdata);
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
    if (!data || !StatusFromQuotaJson(*data, out) || out.percent < 0) {
        err = "EcoFlow API: no battery level in reply (device without a battery?)";
        return false;
    }
    return true;
}

} // namespace ecoflow
