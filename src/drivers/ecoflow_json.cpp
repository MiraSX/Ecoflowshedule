// Shared with the EcoFlowTray companion app; keep both copies in sync.
#include "ecoflow_json.h"

#include <cstdlib>
#include <cstdio>

namespace ecoflow {

namespace {
struct Parser {
    const std::string &s;
    size_t i = 0;
    int depth = 0;

    void Ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; }

    static void Utf8(std::string &out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool Hex4(unsigned &v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }

    bool Str(std::string &out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) return false;
            char e = s[i++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp;
                if (!Hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    i += 2;
                    unsigned lo;
                    if (!Hex4(lo)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                Utf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool Value(Json &v) {
        if (++depth > 64) return false;
        Ws();
        if (i >= s.size()) return false;
        char c = s[i];
        bool ok = false;
        if (c == '{') {
            v.type = Json::Object;
            ++i; Ws();
            if (i < s.size() && s[i] == '}') { ++i; ok = true; }
            else for (;;) {
                Ws();
                std::string k;
                if (!Str(k)) break;
                Ws();
                if (i >= s.size() || s[i] != ':') break;
                ++i;
                Json child;
                if (!Value(child)) break;
                v.obj[k] = std::move(child);
                Ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; ok = true; }
                break;
            }
        } else if (c == '[') {
            v.type = Json::Array;
            ++i; Ws();
            if (i < s.size() && s[i] == ']') { ++i; ok = true; }
            else for (;;) {
                Json child;
                if (!Value(child)) break;
                v.arr.push_back(std::move(child));
                Ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; ok = true; }
                break;
            }
        } else if (c == '"') {
            v.type = Json::String;
            ok = Str(v.str);
        } else if (s.compare(i, 4, "true") == 0) { v.type = Json::Bool; v.b = true; i += 4; ok = true; }
        else if (s.compare(i, 5, "false") == 0) { v.type = Json::Bool; i += 5; ok = true; }
        else if (s.compare(i, 4, "null") == 0) { i += 4; ok = true; }
        else if (c == '-' || (c >= '0' && c <= '9')) {
            size_t st = i;
            while (i < s.size() && (s[i] == '-' || s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E' ||
                                    (s[i] >= '0' && s[i] <= '9'))) ++i;
            std::string n = s.substr(st, i - st);
            char *end = nullptr;
            v.type = Json::Number;
            v.num = strtod(n.c_str(), &end);
            ok = end && *end == '\0';
        }
        --depth;
        return ok;
    }
};
} // namespace

bool Json::Parse(const std::string &text) {
    *this = Json();
    Parser p{text};
    Json v;
    if (!p.Value(v)) return false;
    p.Ws();
    if (p.i != text.size()) return false;
    *this = std::move(v);
    return true;
}

const Json *Json::Get(const std::string &key) const {
    if (type != Object) return nullptr;
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

std::string Json::GetString(const std::string &key, const std::string &def) const {
    const Json *v = Get(key);
    if (!v) return def;
    if (v->type == String) return v->str;
    if (v->type == Number) {
        char buf[64];
        if (v->num == (double)(long long)v->num) snprintf(buf, sizeof buf, "%lld", (long long)v->num);
        else snprintf(buf, sizeof buf, "%g", v->num);
        return buf;
    }
    return def;
}

bool Json::GetNumber(const std::string &key, double &out) const {
    const Json *v = Get(key);
    if (!v) return false;
    if (v->type == Number) { out = v->num; return true; }
    if (v->type == Bool) { out = v->b ? 1 : 0; return true; }
    if (v->type == String && !v->str.empty()) {
        char *end = nullptr;
        double d = strtod(v->str.c_str(), &end);
        if (end && *end == '\0') { out = d; return true; }
    }
    return false;
}

std::string JsonEscape(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o += (char)c;
        }
    }
    return o + "\"";
}

} // namespace ecoflow
