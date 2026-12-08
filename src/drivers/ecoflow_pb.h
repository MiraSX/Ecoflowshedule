// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// Minimal protobuf wire-format reader (no schema): walks the fields of one message.
#include <cstdint>
#include <cstring>
#include <string>

namespace ecoflow {

struct PbField {
    uint32_t num = 0;
    int wire = 0;            // 0 varint, 1 fixed64, 2 length-delimited, 5 fixed32
    uint64_t varint = 0;     // wire 0
    uint32_t fixed32 = 0;    // wire 5
    uint64_t fixed64 = 0;    // wire 1
    const unsigned char *data = nullptr; // wire 2
    size_t len = 0;                      // wire 2
    float AsFloat() const { float f; std::memcpy(&f, &fixed32, 4); return f; }
    std::string Bytes() const { return std::string((const char *)data, len); }
};

class PbReader {
public:
    PbReader(const void *p, size_t n) : p_((const unsigned char *)p), end_(p_ + n) {}
    explicit PbReader(const std::string &s) : PbReader(s.data(), s.size()) {}
    explicit PbReader(const PbField &f) : PbReader(f.data, f.len) {}
    // Reads the next field; false at the end or on malformed data (then Bad() is true).
    bool Next(PbField &f);
    bool Bad() const { return bad_; }

private:
    bool Varint(uint64_t &v);
    const unsigned char *p_, *end_;
    bool bad_ = false;
};

// True when the whole buffer parses as a protobuf message (a cheap "is this a sub-message" test).
bool PbLooksLikeMessage(const PbField &f);

} // namespace ecoflow
