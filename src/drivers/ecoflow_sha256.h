// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// Portable SHA-256 and HMAC-SHA256 (for signing EcoFlow Developer API requests).
#include <string>

namespace ecoflow {

std::string Sha256(const std::string &data);                           // 32 raw bytes
std::string HmacSha256(const std::string &key, const std::string &msg); // 32 raw bytes
std::string ToHexLower(const std::string &bytes);

} // namespace ecoflow
