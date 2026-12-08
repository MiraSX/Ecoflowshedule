// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// What one reading of an EcoFlow station says about its battery. Shared by the tray app and the
// BatteryHub driver.
#include <cstdint>
#include <string>

namespace ecoflow {

struct EcoStatus {
    int percent = -1;          // 0..100, -1 while unknown
    float precisePercent = -1; // e.g. 46.3, -1 when the station did not send it
    int chargeState = -1;      // 0 idle, 1 discharging, 2 charging, -1 unknown
    float batteryWatts = 0;    // battery power as the station reports it (sign not verified)
    bool hasWatts = false;
    int remainMinutes = -1;    // time to full when charging, to the floor when discharging; -1 unknown
    int64_t updatedUnix = 0;   // when the last reading arrived (seconds, 0 = never)
    std::string error;         // last problem, in English, empty when fine
    bool Charging() const { return chargeState == 2; }
};

// Merges a fresh partial reading into what is already known (only fields the new one carries).
inline void MergeStatus(EcoStatus &into, const EcoStatus &from) {
    if (from.percent >= 0) into.percent = from.percent;
    if (from.precisePercent >= 0) into.precisePercent = from.precisePercent;
    if (from.chargeState >= 0) into.chargeState = from.chargeState;
    if (from.hasWatts) { into.batteryWatts = from.batteryWatts; into.hasWatts = true; }
    if (from.remainMinutes >= 0) into.remainMinutes = from.remainMinutes;
    if (from.updatedUnix) into.updatedUnix = from.updatedUnix;
}

} // namespace ecoflow
