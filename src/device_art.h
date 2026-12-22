#pragma once
// Outline pictures of devices that Segoe Fluent Icons has no symbol for (EcoFlow power stations and their
// accessories), drawn by the app itself so they are sharp at every size and take the text colour.
// Portable: no Windows calls.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace device_art {

// One line or area of a picture in a 24 x 24 view box. `d` is SVG-like path data with absolute M L H V C Z,
// plus "R x y w h r" (rounded rectangle) and "O cx cy r" (circle).
struct Shape {
    const char* d;
    double stroke;    // line width; 0 = filled (even-odd)
    int minSize = 0;  // small details: only in pictures at least this many pixels large
};

struct Icon {
    const wchar_t* id;    // stored in the settings
    const wchar_t* name;  // English UI phrase
    const Shape* shapes;
    size_t count;
};

const Icon* All(size_t& count);
const Icon* Find(const std::wstring& id);

// The picture of an EcoFlow device by its model name ("EcoFlow DELTA 2 Max" -> "delta").
std::wstring ForEcoFlowModel(const std::wstring& model);

struct Coverage {
    int w = 0, h = 0;
    std::vector<std::uint8_t> a;  // 0..255, row by row
};
// `size` pixels square before it is cropped to its ink.
Coverage Render(const Icon& icon, int size);

}  // namespace device_art
