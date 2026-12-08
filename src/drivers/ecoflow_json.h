// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// A small JSON reader: enough for EcoFlow API responses (objects, arrays, strings, numbers, bools).
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ecoflow {

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;

    // Parses text; returns false (and leaves *this Null) on malformed input.
    bool Parse(const std::string &text);

    const Json *Get(const std::string &key) const; // null when absent or not an object
    // Convenience readers that also accept numbers sent as strings ("0", "8883").
    std::string GetString(const std::string &key, const std::string &def = "") const;
    bool GetNumber(const std::string &key, double &out) const;
};

std::string JsonEscape(const std::string &s); // quoted JSON string literal

} // namespace ecoflow
