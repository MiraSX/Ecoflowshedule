// Shared with the EcoFlowTray companion app; keep both copies in sync.
#include "ecoflow_pb.h"

namespace ecoflow {

bool PbReader::Varint(uint64_t &v) {
    v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (p_ >= end_) return false;
        unsigned char b = *p_++;
        v |= (uint64_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

bool PbReader::Next(PbField &f) {
    if (bad_ || p_ >= end_) return false;
    uint64_t key;
    if (!Varint(key)) { bad_ = true; return false; }
    f = PbField();
    f.num = (uint32_t)(key >> 3);
    f.wire = (int)(key & 7);
    if (f.num == 0) { bad_ = true; return false; }
    switch (f.wire) {
    case 0:
        if (!Varint(f.varint)) { bad_ = true; return false; }
        return true;
    case 1:
        if (end_ - p_ < 8) { bad_ = true; return false; }
        for (int i = 7; i >= 0; --i) f.fixed64 = (f.fixed64 << 8) | p_[i];
        p_ += 8;
        return true;
    case 2: {
        uint64_t n;
        if (!Varint(n) || n > (uint64_t)(end_ - p_)) { bad_ = true; return false; }
        f.data = p_;
        f.len = (size_t)n;
        p_ += n;
        return true;
    }
    case 5:
        if (end_ - p_ < 4) { bad_ = true; return false; }
        f.fixed32 = (uint32_t)p_[0] | (uint32_t)p_[1] << 8 | (uint32_t)p_[2] << 16 | (uint32_t)p_[3] << 24;
        p_ += 4;
        return true;
    default:
        bad_ = true;
        return false;
    }
}

bool PbLooksLikeMessage(const PbField &f) {
    if (f.wire != 2) return false;
    PbReader r(f);
    PbField x;
    int n = 0;
    while (r.Next(x)) ++n;
    return !r.Bad() && (n > 0 || f.len == 0);
}

} // namespace ecoflow
