// Unit tests for the portable EcoFlow core. Build and run: make test (tests/ecoflow_protocol_test.cpp)
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/drivers/ecoflow_protocol.h"
#include "../src/drivers/ecoflow_json.h"
#include "../src/drivers/ecoflow_pb.h"
#include "../src/drivers/ecoflow_sha256.h"

using namespace ecoflow;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } \
    } while (0)

// --- protobuf writer helpers for building test frames ---
static std::string Varint(uint64_t v) {
    std::string s;
    do { unsigned char b = v & 0x7F; v >>= 7; if (v) b |= 0x80; s += (char)b; } while (v);
    return s;
}
static std::string FVarint(uint32_t n, uint64_t v) { return Varint((uint64_t)n << 3 | 0) + Varint(v); }
static std::string FFloat(uint32_t n, float f) {
    uint32_t u; memcpy(&u, &f, 4);
    std::string s = Varint((uint64_t)n << 3 | 5);
    for (int i = 0; i < 4; ++i) s += (char)(u >> (8 * i));
    return s;
}
static std::string FBytes(uint32_t n, const std::string &b) { return Varint((uint64_t)n << 3 | 2) + Varint(b.size()) + b; }

static std::string StreamFrame(uint32_t soc, float fsoc, float power, int enc = 0, int seq = 0) {
    std::string cmd21_3 = FFloat(517, 120.0f) + FFloat(518, power);
    std::string cmd21_2 = FBytes(1, cmd21_3) + FVarint(7, 100) + FVarint(9, soc) + FVarint(13, 480) + FFloat(15, fsoc);
    std::string pdata = FBytes(1, cmd21_2);
    if (enc) for (char &c : pdata) c = (char)(c ^ (seq & 0xFF));
    std::string header = FBytes(1, pdata) + FVarint(2, 2) + FVarint(3, 32) + FVarint(6, enc) + FVarint(8, 254) +
                         FVarint(9, 21) + FVarint(14, seq);
    return FBytes(1, header);
}

static std::string Frame(uint32_t func, uint32_t id, const std::string &pdata, int enc = 0, int seq = 0) {
    std::string p = pdata;
    if (enc) for (char &c : p) c = (char)(c ^ (seq & 0xFF));
    std::string header = FBytes(1, p) + FVarint(2, 2) + FVarint(3, 32) + FVarint(6, enc) + FVarint(8, func) +
                         FVarint(9, id) + FVarint(14, seq);
    return FBytes(1, header);
}

static void TestNewGenProto() {
    // DELTA 3 / RIVER 3 / DELTA Pro 3: DisplayPropertyUpload 254/21
    std::string disp = FVarint(1, 0) + FFloat(3, 300.0f) + FFloat(4, 45.5f) + FFloat(242, 71.0f) + FVarint(254, 300) +
                       FVarint(255, 5999) + FFloat(262, 72.4f) + FVarint(268, 410) + FVarint(269, 55) +
                       FVarint(281, 2) + FVarint(282, 2);
    EcoStatus d;
    CHECK(DecodeMqttPayload(Frame(254, 21, disp, 1, 0x5A), d));
    CHECK(d.percent == 72 && std::fabs(d.precisePercent - 72.4f) < 0.01f && d.socRank == 3);
    CHECK(d.Charging() && d.RemainMinutes() == 55);
    CHECK(std::fabs(d.inWatts - 300) < 0.1f && std::fabs(d.outWatts - 45.5f) < 0.1f);

    // partial update with only the pack level must not replace the system level
    EcoStatus merged = d;
    CHECK(DecodeMqttPayload(Frame(254, 21, FFloat(242, 20.0f)), merged));
    CHECK(merged.percent == 72);
    // but a newer system level does
    CHECK(DecodeMqttPayload(Frame(254, 21, FFloat(262, 73.0f)), merged));
    CHECK(merged.percent == 73);

    // RIVER 3 Plus style: no cms value, only bms
    EcoStatus r;
    CHECK(DecodeMqttPayload(Frame(254, 21, FFloat(242, 33.0f) + FVarint(281, 1) + FVarint(254, 120)), r));
    CHECK(r.percent == 33 && r.ChargeState() == 1 && r.RemainMinutes() == 120);

    // no state reported: decided from input vs output power
    EcoStatus w;
    CHECK(DecodeMqttPayload(Frame(254, 21, FFloat(262, 50.0f) + FFloat(3, 0.0f) + FFloat(4, 120.0f) + FVarint(268, 90)), w));
    CHECK(w.ChargeState() == 1 && w.RemainMinutes() == 90);

    // CMS heartbeat 32/2
    EcoStatus c;
    std::string cms = FBytes(1, FVarint(9, 50) + FVarint(12, 30) + FVarint(13, 600) + FFloat(15, 81.5f));
    CHECK(DecodeMqttPayload(Frame(32, 2, cms), c));
    CHECK(c.percent == 82 && c.socRank == 2);

    // STREAM AC 5000 runtime 254/39 -> sysConfig 33 -> f32ShowSoc 6
    EcoStatus s5;
    CHECK(DecodeMqttPayload(Frame(254, 39, FVarint(1, 3) + FBytes(33, FVarint(1, 1) + FFloat(6, 64.2f))), s5));
    CHECK(s5.percent == 64 && s5.socRank == 3);
    CHECK(DecodeMqttPayload(Frame(32, 2, cms), s5));
    CHECK(s5.percent == 64); // pack-level heartbeat does not override

    // PowerStream heartbeat 20/1, battery level field 31
    EcoStatus ps;
    CHECK(DecodeMqttPayload(Frame(20, 1, FVarint(1, 0) + FVarint(29, 1500) + FVarint(31, 58)), ps));
    CHECK(ps.percent == 58);

    // set replies / runtime frames are ignored
    EcoStatus ig;
    CHECK(!DecodeMqttPayload(Frame(254, 22, FFloat(262, 10.0f)), ig));

    // device without battery (Smart Meter style display upload): power only, no level
    EcoStatus m;
    CHECK(DecodeMqttPayload(Frame(254, 21, FFloat(3, 12.0f)), m));
    CHECK(m.percent == -1);

    // the get-all request parses back as one header with src/dest 32
    std::string req = ProtobufGetAllPayload(1234);
    PbReader top(req);
    PbField f;
    CHECK(top.Next(f) && f.num == 1 && f.wire == 2);
    PbReader hr(f);
    PbField x;
    int src = -1, dest = -1, seq = -1;
    std::string from;
    while (hr.Next(x)) {
        if (x.num == 2) src = (int)x.varint;
        if (x.num == 3) dest = (int)x.varint;
        if (x.num == 14) seq = (int)x.varint;
        if (x.num == 23) from = x.Bytes();
    }
    CHECK(src == 32 && dest == 32 && seq == 1234 && from == "Android");
}

static void TestOldJsonModels() {
    auto mqtt = [](const std::string &params) {
        EcoStatus s;
        DecodeMqttPayload("{\"id\":1,\"version\":\"1.0\",\"params\":" + params + "}", s);
        return s;
    };
    // DELTA / DELTA Pro
    EcoStatus d = mqtt(R"({"ems.lcdShowSoc":77,"ems.f32LcdShowSoc":77.3,"bmsMaster.soc":80,"ems.chgRemainTime":5999,
        "ems.dsgRemainTime":340,"pd.wattsInSum":0,"pd.wattsOutSum":210})");
    CHECK(d.percent == 77 && d.ChargeState() == 1 && d.RemainMinutes() == 340);
    // DELTA 2 / RIVER 2
    EcoStatus d2 = mqtt(R"({"bms_emsStatus.lcdShowSoc":41,"bms_bmsStatus.soc":44,"bms_emsStatus.chgRemainTime":95,
        "bms_emsStatus.dsgRemainTime":5999,"pd.wattsInSum":400,"pd.wattsOutSum":20})");
    CHECK(d2.percent == 41 && d2.Charging() && d2.RemainMinutes() == 95);
    // RIVER (gen 1)
    CHECK(mqtt(R"({"pd.soc":90,"pd.wattsInSum":0,"pd.wattsOutSum":0})").percent == 90);
    // RIVER mini
    CHECK(mqtt(R"({"inv.soc":15})").percent == 15);
    // WAVE 2
    EcoStatus wv = mqtt(R"({"bms.soc":62,"pd.batDsgRemain":180})");
    CHECK(wv.percent == 62 && wv.dsgMinutes == 180);
    // Glacier
    CHECK(mqtt(R"({"bms_emsStatus.f32LcdSoc":53.6,"bms_bmsStatus.inWatts":0,"bms_bmsStatus.outWatts":60})").percent == 54);
    // partial update without a level still counts as data, keeps percent unknown
    EcoStatus p = mqtt(R"({"pd.wattsInSum":100,"pd.wattsOutSum":5})");
    CHECK(p.percent == -1 && p.inWatts == 100);
    // public API models
    EcoStatus err;
    std::string e;
    CHECK(ParseOpenQuota(R"({"code":"0","data":{"20_1.batSoc":47}})", err, e) && err.percent == 47);
    EcoStatus dp3;
    CHECK(ParseOpenQuota(R"({"code":"0","data":{"cmsBattSoc":88.2,"bmsBattSoc":90,"cmsChgDsgState":0}})", dp3, e));
    CHECK(dp3.percent == 88 && dp3.ChargeState() == 0);
    EcoStatus po;
    CHECK(ParseOpenQuota(R"({"code":"0","data":{"bpSoc":35}})", po, e) && po.percent == 35);
    EcoStatus shp;
    CHECK(ParseOpenQuota(R"({"code":"0","data":{"heartbeat.backupBatPer":99}})", shp, e) && shp.percent == 99);
    EcoStatus none;
    CHECK(!ParseOpenQuota(R"({"code":"0","data":{"powInSumW":10}})", none, e));
}

// RIVER 2 Pro charging from solar: totals say charging, the AC-only inverter message says 0 / 0.
// The AC figures must not overwrite the totals, or "charging" flips and low-battery alerts repeat.
static void TestRiver2NoFlip() {
    EcoStatus st;
    auto feed = [&](const std::string &params) {
        EcoStatus part;
        CHECK(DecodeMqttPayload("{\"params\":" + params + "}", part));
        MergeStatus(st, part);
    };
    feed(R"({"bms_emsStatus.lcdShowSoc":8,"pd.soc":8,"pd.wattsInSum":110,"pd.wattsOutSum":4})");
    CHECK(st.percent == 8 && st.Charging());
    for (int i = 0; i < 5; ++i) {
        feed(R"({"inv.inputWatts":0,"inv.outputWatts":0,"inv.cfgAcEnabled":0})");
        CHECK(st.Charging());
        feed(R"({"bms_bmsStatus.soc":8,"bms_bmsStatus.inWatts":0,"bms_bmsStatus.outWatts":0})");
        CHECK(st.Charging());
        feed(R"({"pd.wattsInSum":108,"pd.wattsOutSum":3})");
        CHECK(st.Charging());
    }
    feed(R"({"pd.wattsInSum":0,"pd.wattsOutSum":40})"); // unplugged
    CHECK(st.ChargeState() == 1);
    // RIVER mini has only inv.* and still gets a state
    EcoStatus mini;
    CHECK(DecodeMqttPayload(R"({"params":{"inv.soc":30,"inv.inputWatts":0,"inv.outputWatts":60}})", mini));
    CHECK(mini.ChargeState() == 1);
}

static void TestModels() {
    CHECK(ModelFromSerial("BK12ZEB4ABCDEF01") == "STREAM Pro");
    CHECK(ModelFromSerial("BK11ZEB4ABCDEF01") == "STREAM Ultra");
    CHECK(ModelFromSerial("R331ZEB4ABCDEF01") == "DELTA 2");
    CHECK(ModelFromSerial("DCABZ8ZE1234") == "DELTA Pro");
    CHECK(ModelFromSerial("DC01ABCD") == "Alternator Charger");
    CHECK(ModelFromSerial("MR51ZAB") == "DELTA Pro 3");
    CHECK(ModelFromSerial("BK99X") == "STREAM");
    CHECK(ModelFromSerial("XXXX") == "");
    CHECK(ModelFromSerial("") == "");
}

static void TestSha() {
    CHECK(ToHexLower(Sha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(ToHexLower(Sha256("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    // RFC 4231 test case 2
    CHECK(ToHexLower(HmacSha256("Jefe", "what do ya want for nothing?")) ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    // key longer than the block
    CHECK(ToHexLower(HmacSha256(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First")) ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

static void TestBase64() {
    CHECK(Base64("") == "");
    CHECK(Base64("f") == "Zg==");
    CHECK(Base64("fo") == "Zm8=");
    CHECK(Base64("foo") == "Zm9v");
    CHECK(Base64("пароль") == "0L/QsNGA0L7Qu9GM");
}

static void TestJson() {
    Json j;
    CHECK(j.Parse(R"({"a":1,"b":"xé","c":[true,null,{"d":-2.5e1}],"e":"42"})"));
    double v;
    CHECK(j.GetNumber("a", v) && v == 1);
    CHECK(j.GetString("b") == "x\xc3\xa9");
    CHECK(j.Get("c")->arr.size() == 3 && j.Get("c")->arr[2].Get("d")->num == -25);
    CHECK(j.GetNumber("e", v) && v == 42);
    CHECK(!j.Parse("{\"a\":}"));
    CHECK(!j.Parse("{} x"));
    CHECK(JsonEscape("a\"b\\\n") == "\"a\\\"b\\\\\\n\"");
}

static void TestLogin() {
    CHECK(LoginBody("me@x.ua", "p@ss") ==
          R"({"email":"me@x.ua","password":"cEBzcw==","scene":"IOT_APP","userType":"ECOFLOW"})");
    EcoLogin l;
    std::string err;
    CHECK(ParseLogin(R"({"code":"0","message":"Success","data":{"token":"T","user":{"userId":"1234567","name":"n"}}})", l, err));
    CHECK(l.token == "T" && l.userId == "1234567");
    CHECK(!ParseLogin(R"({"code":"2026","message":"Incorrect password"})", l, err));
    CHECK(err.find("Incorrect password") != std::string::npos);

    EcoMqttCreds c;
    CHECK(ParseCertification(R"({"code":"0","message":"Success","data":{"url":"mqtt-e.ecoflow.com","port":"8883","protocol":"mqtts","certificateAccount":"app-u","certificatePassword":"pw"}})", c, err));
    CHECK(c.host == "mqtt-e.ecoflow.com" && c.port == 8883 && c.user == "app-u" && c.password == "pw");
    CHECK(MqttClientId("77", "ab12") == "ANDROID_AB12_77");
    CHECK(TopicGet("77", "BK1") == "/app/77/BK1/thing/property/get");
}

static void TestStreamProto() {
    EcoStatus s;
    std::string trace;
    CHECK(DecodeMqttPayload(StreamFrame(46, 46.3f, 250.5f), s, &trace));
    CHECK(s.percent == 46);
    CHECK(std::fabs(s.precisePercent - 46.3f) < 0.01f);
    CHECK(s.hasWatts && std::fabs(s.batteryWatts - 250.5f) < 0.01f);
    CHECK(trace.find("[battery]") != std::string::npos);

    // XOR-"encrypted" frame
    EcoStatus e;
    CHECK(DecodeMqttPayload(StreamFrame(81, 80.6f, -90.0f, 1, 0x1234A7), e));
    CHECK(e.percent == 81);

    // Two frames in one message: the last one wins
    EcoStatus two;
    CHECK(DecodeMqttPayload(StreamFrame(10, 10.2f, 1) + StreamFrame(11, 11.0f, 2), two));
    CHECK(two.percent == 11);

    // A packet where field 9 and 15 disagree (another message type) must not set a level
    EcoStatus bad;
    std::string other = FBytes(1, FBytes(1, FBytes(1, FVarint(9, 3) + FFloat(15, 77.0f))) + FVarint(9, 50));
    DecodeMqttPayload(other, bad);
    CHECK(bad.percent == -1);

    // Garbage must not crash or produce a level
    EcoStatus g;
    CHECK(!DecodeMqttPayload(std::string("\xff\xff\xff\x01\x02", 5), g));
    CHECK(g.percent == -1);
}

static void TestJsonQuota() {
    EcoStatus s;
    std::string err;
    // STREAM Pro (public API sample values from hassio-ecoflow-cloud)
    CHECK(ParseOpenQuota(R"({"code":"0","message":"Success","data":{"cmsBattSoc":43.0,"soc":46,"bmsBattSoc":46.0,
        "f32ShowSoc":46.317574,"cmsChgDsgState":2,"cmsChgRemTime":88,"cmsDsgRemTime":5939,"powGetBpCms":1915.0862}})", s, err));
    CHECK(s.percent == 43);
    CHECK(s.ChargeState() == 2 && s.Charging());
    CHECK(s.RemainMinutes() == 88);
    CHECK(s.hasWatts && s.batteryWatts > 1915);

    // STREAM Ultra: cmsBattSoc 0, real level in soc
    EcoStatus u;
    CHECK(ParseOpenQuota(R"({"code":"0","message":"Success","data":{"cmsBattSoc":0.0,"soc":64,"cmsChgDsgState":1,"cmsDsgRemTime":6000}})", u, err));
    CHECK(u.percent == 64 && u.ChargeState() == 1 && u.RemainMinutes() == -1);

    // Empty battery is 0, not unknown
    EcoStatus z;
    CHECK(ParseOpenQuota(R"({"code":"0","data":{"cmsBattSoc":0,"soc":0}})", z, err));
    CHECK(z.percent == 0);

    CHECK(!ParseOpenQuota(R"({"code":"8521","message":"signature is wrong"})", s, err));
    CHECK(err.find("signature") != std::string::npos);

    // MQTT JSON (older stations)
    EcoStatus m;
    CHECK(DecodeMqttPayload(R"({"id":1,"params":{"bmsMaster.soc":77}})", m));
    CHECK(m.percent == 77);
}

static void TestOpenSign() {
    std::map<std::string, std::string> p{{"sn", "BK12345678"}};
    std::string s = OpenApiSignString(p, "AK", "123456", "1765152000000");
    CHECK(s == "sn=BK12345678&accessKey=AK&nonce=123456&timestamp=1765152000000");
    CHECK(OpenApiSign("SK", s) == ToHexLower(HmacSha256("SK", s)));
    CHECK(OpenApiSign("SK", s).size() == 64);
    std::map<std::string, std::string> q{{"z", "1"}, {"a", "2"}};
    CHECK(OpenApiSignString(q, "AK", "1", "2") == "a=2&z=1&accessKey=AK&nonce=1&timestamp=2");
}

int main() {
    TestSha();
    TestBase64();
    TestJson();
    TestLogin();
    TestStreamProto();
    TestJsonQuota();
    TestOpenSign();
    TestNewGenProto();
    TestOldJsonModels();
    TestModels();
    TestRiver2NoFlip();
    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    printf("all tests passed\n");
    return 0;
}
