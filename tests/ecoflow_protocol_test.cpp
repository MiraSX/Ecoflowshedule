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
    CHECK(s.chargeState == 2 && s.Charging());
    CHECK(s.remainMinutes == 88);
    CHECK(s.hasWatts && s.batteryWatts > 1915);

    // STREAM Ultra: cmsBattSoc 0, real level in soc
    EcoStatus u;
    CHECK(ParseOpenQuota(R"({"code":"0","message":"Success","data":{"cmsBattSoc":0.0,"soc":64,"cmsChgDsgState":1,"cmsDsgRemTime":6000}})", u, err));
    CHECK(u.percent == 64 && u.chargeState == 1 && u.remainMinutes == -1);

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
    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    printf("all tests passed\n");
    return 0;
}
