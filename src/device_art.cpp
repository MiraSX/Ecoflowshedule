#include "device_art.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace device_art {
namespace {

// Lines are 1.6 units wide: a little over one pixel at the strip's 18 px, like the system symbols.
constexpr double kLine = 1.6, kThin = 1.2;

// RIVER 2 / RIVER 3: a low box with one carrying handle across the top.
const Shape kRiver[] = {
    { "R 2 8.2 20 12 2.6", kLine },
    { "M 5.6 8.2 V 6.4 C 5.6 4.9 6.5 4 8 4 H 16 C 17.5 4 18.4 4.9 18.4 6.4 V 8.2", kLine },
    { "R 8.6 11 6.8 3.4 0.8", 0 },
    { "M 8.8 17.2 H 15.2", kThin, 24 },
    { "O 5.3 12.6 0.8", 0, 24 },
    { "O 5.3 16.2 0.8", 0, 24 },
    { "O 18.7 12.6 0.8", 0, 24 },
    { "O 18.7 16.2 0.8", 0, 24 },
};

// DELTA 2 / DELTA 3: a taller box with a raised handle at each end.
const Shape kDelta[] = {
    { "R 2 7.4 20 13 2.2", kLine },
    { "M 3.4 7.4 V 5.2 C 3.4 4.2 4 3.6 5 3.6 H 7 C 8 3.6 8.6 4.2 8.6 5.2 V 7.4", kLine },
    { "M 15.4 7.4 V 5.2 C 15.4 4.2 16 3.6 17 3.6 H 19 C 20 3.6 20.6 4.2 20.6 5.2 V 7.4", kLine },
    { "R 7.6 10.4 8.8 3.8 0.8", 0 },
    { "R 5 16.4 2.6 1.6 0.5", 0, 24 },
    { "R 8.8 16.4 2.6 1.6 0.5", 0, 24 },
    { "R 12.6 16.4 2.6 1.6 0.5", 0, 24 },
    { "R 16.4 16.4 2.6 1.6 0.5", 0, 24 },
};

// DELTA Pro / DELTA Pro 3: the large box on wheels.
const Shape kDeltaPro[] = {
    { "R 2 6 20 12.4 2", kLine },
    { "M 3.2 6 V 4.2 C 3.2 3.2 3.8 2.6 4.8 2.6 H 19.2 C 20.2 2.6 20.8 3.2 20.8 4.2 V 6", kLine },
    { "R 7.6 9 8.8 3.8 0.8", 0 },
    { "M 6 15.4 H 18", kThin, 24 },
    { "O 6.2 20 2.2", 0 },
    { "O 17.8 20 2.2", 0 },
};

// DELTA Pro Ultra: the inverter standing on its battery.
const Shape kDeltaUltra[] = {
    { "R 3 2.4 18 8.6 1.8", kLine },
    { "R 3 11 18 10.6 1.8", kLine },
    { "R 8 5 8 3.2 0.7", 0 },
    { "M 6.6 14.4 V 18.2 M 17.4 14.4 V 18.2", kLine },
    { "M 10 16.3 H 14", kThin, 24 },
};

// STREAM Ultra / Pro / Max / AC: an upright cabinet with a light bar.
const Shape kStream[] = {
    { "R 5 1.8 14 19.4 2.8", kLine },
    { "M 5 6.4 H 19", kThin },
    { "M 12 10 V 16.6", 1.9 },
    { "M 8 22.4 H 9.6 M 14.4 22.4 H 16", kThin, 24 },
    { "O 8 4.2 0.6", 0, 24 },
};

// STREAM Microinverter / PowerStream: a flat finned box with its cables.
const Shape kInverter[] = {
    { "R 2 4.6 20 10.4 1.8", kLine },
    { "M 6.4 8 V 11.6 M 9.4 8 V 11.6", kThin },
    { "O 16.4 9.8 1.5", 0 },
    { "M 7 15 V 20.6 M 17 15 V 20.6", kLine },
    { "M 12 15 V 18.4", kLine, 24 },
};

// WAVE: a portable air conditioner with its round outlet.
const Shape kWave[] = {
    { "R 2 5 20 14.6 2.6", kLine },
    { "O 9 12.3 4", kLine },
    { "O 9 12.3 1.3", 0 },
    { "M 16 9.4 H 19 M 16 12.3 H 19 M 16 15.2 H 19", kThin },
    { "M 5.4 21.8 H 7.4 M 16.6 21.8 H 18.6", kThin, 24 },
};

// Smart Home Panel / Smart Meter: a wall box with rows of breakers.
const Shape kPanel[] = {
    { "R 4 2 16 20 2", kLine },
    { "R 7.6 5 8.8 3.6 0.7", 0 },
    { "M 8 12 H 11 M 13 12 H 16 M 8 15 H 11 M 13 15 H 16 M 8 18 H 11 M 13 18 H 16", kThin },
};

// Smart Generator: an engine box inside a tube frame.
const Shape kGenerator[] = {
    { "R 2 4 20 15.4 2.4", kLine },
    { "R 5.4 7.4 7.4 8.6 1", 0 },
    { "O 17 11.7 2.4", kThin },
    { "M 5 19.4 V 21.6 M 19 19.4 V 21.6", kLine },
};

// Any other power station: a battery with a bolt.
const Shape kStation[] = {
    { "R 3 5.4 18 15.8 2.6", kLine },
    { "M 8.4 5.4 V 3 H 15.6 V 5.4", kLine },
    { "M 13.2 8.2 L 8.4 14 H 11.4 L 10.6 18.4 L 15.6 12.2 H 12.4 Z", 0 },
};

#define ART(id, name, shapes) { id, name, shapes, std::size(shapes) }
const Icon kIcons[] = {
    ART(L"stream", L"EcoFlow STREAM", kStream),
    ART(L"river", L"EcoFlow RIVER", kRiver),
    ART(L"delta", L"EcoFlow DELTA", kDelta),
    ART(L"deltapro", L"EcoFlow DELTA Pro", kDeltaPro),
    ART(L"deltaultra", L"EcoFlow DELTA Pro Ultra", kDeltaUltra),
    ART(L"inverter", L"Microinverter", kInverter),
    ART(L"wave", L"EcoFlow WAVE", kWave),
    ART(L"panel", L"Smart panel", kPanel),
    ART(L"generator", L"Generator", kGenerator),
    ART(L"station", L"Power station", kStation),
};
#undef ART

struct Edge { double x0, y0, x1, y1; };

std::vector<Edge> Flatten(const char* d) {
    std::vector<Edge> e;
    double x = 0, y = 0, sx = 0, sy = 0;
    auto num = [&] { char* end = nullptr; double v = std::strtod(d, &end); d = end; return v; };
    auto line = [&](double nx, double ny) { e.push_back({ x, y, nx, ny }); x = nx; y = ny; };
    auto curve = [&](double ax, double ay, double bx, double by, double cx, double cy) {
        const double x0 = x, y0 = y;
        for (int i = 1; i <= 8; i++) {
            const double t = i / 8.0, u = 1 - t;
            line(u * u * u * x0 + 3 * u * u * t * ax + 3 * u * t * t * bx + t * t * t * cx,
                 u * u * u * y0 + 3 * u * u * t * ay + 3 * u * t * t * by + t * t * t * cy);
        }
    };
    auto rounded = [&](double l, double t, double w, double h, double r) {
        const double k = r * 0.4477, right = l + w, b = t + h;  // control points of a quarter circle
        x = l + r; y = t;
        line(right - r, t); curve(right - k, t, right, t + k, right, t + r);
        line(right, b - r); curve(right, b - k, right - k, b, right - r, b);
        line(l + r, b);     curve(l + k, b, l, b - k, l, b - r);
        line(l, t + r);     curve(l, t + k, l + k, t, l + r, t);
    };
    for (;;) {
        while (*d == ' ') d++;
        if (!*d) return e;
        double a[6];
        auto take = [&](int n) { for (int i = 0; i < n; i++) a[i] = num(); };
        switch (*d++) {
            case 'M': take(2); x = sx = a[0]; y = sy = a[1]; break;
            case 'L': take(2); line(a[0], a[1]); break;
            case 'H': take(1); line(a[0], y); break;
            case 'V': take(1); line(x, a[0]); break;
            case 'C': take(6); curve(a[0], a[1], a[2], a[3], a[4], a[5]); break;
            case 'Z': line(sx, sy); break;
            case 'R': take(5); rounded(a[0], a[1], a[2], a[3], a[4]); break;
            case 'O': take(3); rounded(a[0] - a[2], a[1] - a[2], 2 * a[2], 2 * a[2], a[2]); break;
            default: return e;
        }
    }
}

bool Inside(const std::vector<Edge>& edges, double stroke, double px, double py) {
    if (stroke <= 0) {
        bool in = false;
        for (const Edge& g : edges)
            if ((g.y0 <= py) != (g.y1 <= py) && g.x0 + (py - g.y0) * (g.x1 - g.x0) / (g.y1 - g.y0) > px) in = !in;
        return in;
    }
    const double r2 = stroke * stroke / 4;
    for (const Edge& g : edges) {
        const double dx = g.x1 - g.x0, dy = g.y1 - g.y0, len = dx * dx + dy * dy;
        const double t = len > 0 ? std::clamp(((px - g.x0) * dx + (py - g.y0) * dy) / len, 0.0, 1.0) : 0.0;
        const double ex = px - g.x0 - t * dx, ey = py - g.y0 - t * dy;
        if (ex * ex + ey * ey <= r2) return true;
    }
    return false;
}

}  // namespace

const Icon* All(size_t& count) {
    count = std::size(kIcons);
    return kIcons;
}

const Icon* Find(const std::wstring& id) {
    for (const Icon& i : kIcons)
        if (id == i.id) return &i;
    return nullptr;
}

std::wstring ForEcoFlowModel(const std::wstring& model) {
    // First match wins: the longer names come before the families they belong to.
    static const struct { const wchar_t *part, *id; } kModels[] = {
        { L"Microinverter", L"inverter" }, { L"PowerStream", L"inverter" }, { L"Alternator", L"inverter" },
        { L"STREAM", L"stream" }, { L"RIVER", L"river" }, { L"DELTA Pro Ultra", L"deltaultra" },
        { L"DELTA Pro", L"deltapro" }, { L"DELTA", L"delta" }, { L"WAVE", L"wave" },
        { L"Panel", L"panel" }, { L"Meter", L"panel" }, { L"Generator", L"generator" },
    };
    for (const auto& m : kModels)
        if (model.find(m.part) != std::wstring::npos) return m.id;
    return L"station";
}

Coverage Render(const Icon& icon, int size) {
    Coverage out;
    if (size < 1 || size > 1024) return out;
    std::vector<std::pair<std::vector<Edge>, double>> shapes;
    for (size_t i = 0; i < icon.count; i++)
        if (size >= icon.shapes[i].minSize) shapes.push_back({ Flatten(icon.shapes[i].d), icon.shapes[i].stroke });
    const int n = size > 64 ? 2 : 4;  // samples per pixel and direction
    std::vector<std::uint8_t> full((size_t)size * size, 0);
    int x0 = size, y0 = size, x1 = -1, y1 = -1;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int hits = 0;
            for (int s = 0; s < n * n; s++) {
                const double px = (x + (s % n + 0.5) / n) * 24 / size, py = (y + (s / n + 0.5) / n) * 24 / size;
                for (const auto& [edges, stroke] : shapes)
                    if (Inside(edges, stroke, px, py)) { hits++; break; }
            }
            if (!hits) continue;
            full[(size_t)y * size + x] = (std::uint8_t)(hits * 255 / (n * n));
            x0 = std::min(x0, x); x1 = std::max(x1, x);
            y0 = std::min(y0, y); y1 = std::max(y1, y);
        }
    if (x1 < 0) return out;
    out.w = x1 - x0 + 1;
    out.h = y1 - y0 + 1;
    for (int y = y0; y <= y1; y++) out.a.insert(out.a.end(), full.begin() + (size_t)y * size + x0, full.begin() + (size_t)y * size + x1 + 1);
    return out;
}

}  // namespace device_art
