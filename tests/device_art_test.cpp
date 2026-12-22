// The app's own device pictures: every one draws at the sizes in use, and each EcoFlow model gets one.
#include "../src/device_art.h"

#include <cstdio>
#include <set>
#include <string>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)

int main() {
    using namespace device_art;
    size_t count = 0;
    const Icon* icons = All(count);
    std::set<std::wstring> ids;
    for (size_t i = 0; i < count; i++) {
        CHECK(ids.insert(icons[i].id).second);
        CHECK(Find(icons[i].id) == &icons[i]);
        for (int size : { 12, 16, 18, 22, 32, 48, 128 }) {
            const Coverage c = Render(icons[i], size);
            CHECK(c.w > size / 2 && c.w <= size && c.h > size / 2 && c.h <= size);
            CHECK(c.a.size() == (size_t)c.w * c.h);
            size_t ink = 0;
            for (auto v : c.a) ink += v > 127;
            CHECK(ink > 0 && ink < c.a.size() * 9 / 10);  // an outline: neither empty nor a solid block
        }
    }
    CHECK(!Find(L"nothing") && !Find(L""));
    CHECK(Render(icons[0], 0).a.empty());

    CHECK(ForEcoFlowModel(L"EcoFlow STREAM Pro") == L"stream");
    CHECK(ForEcoFlowModel(L"EcoFlow STREAM Microinverter") == L"inverter");
    CHECK(ForEcoFlowModel(L"EcoFlow RIVER 2 Pro") == L"riverpro");
    CHECK(ForEcoFlowModel(L"EcoFlow RIVER 3 Plus") == L"river");
    CHECK(ForEcoFlowModel(L"EcoFlow DELTA Pro") == L"deltapro");
    CHECK(ForEcoFlowModel(L"EcoFlow DELTA 3 Plus") == L"delta3");
    CHECK(ForEcoFlowModel(L"EcoFlow DELTA 3 Ultra Plus") == L"deltapro3");
    CHECK(ForEcoFlowModel(L"EcoFlow DELTA 2 Max") == L"delta");
    CHECK(ForEcoFlowModel(L"EcoFlow DELTA Pro 3") == L"deltapro3");
    CHECK(ForEcoFlowModel(L"EcoFlow DELTA Pro Ultra") == L"deltaultra");
    CHECK(ForEcoFlowModel(L"EcoFlow Smart Home Panel 2") == L"panel");
    CHECK(ForEcoFlowModel(L"EcoFlow") == L"station");
    for (const wchar_t* model : { L"EcoFlow WAVE 3", L"EcoFlow PowerStream", L"EcoFlow Smart Generator", L"EcoFlow Smart Meter" })
        CHECK(Find(ForEcoFlowModel(model)));

    if (!failures) std::puts("device_art_test: OK");
    return failures != 0;
}
