// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// What one reading of an EcoFlow device says about its battery. Shared by the tray app and the
// BatteryHub driver. Every field may be missing: the stations send partial updates.
#include <cstdint>
#include <string>

namespace ecoflow {

struct EcoStatus {
    int percent = -1;          // 0..100, -1 while unknown
    float precisePercent = -1; // e.g. 46.3, -1 when the device did not send it
    int socRank = 0;           // how trustworthy the source of percent is (combined system level > one pack)
    int stateRaw = -1;         // as reported: 0 idle, 1 discharging, 2 charging, -1 not reported
    float inWatts = -1;        // total input / output power, -1 unknown
    float outWatts = -1;
    int wattRank = 0;          // how complete the source of inWatts / outWatts is (all inputs > AC only)
    float batteryWatts = 0;    // battery power as the station reports it (sign not verified)
    bool hasWatts = false;
    int chgMinutes = -1;       // time to full / to empty as reported, -1 unknown, -2 "not applicable"
    int dsgMinutes = -1;
    int64_t updatedUnix = 0;   // when the last reading arrived (seconds, 0 = never)
    std::string error;         // last problem, in English, empty when fine

    // 0 idle, 1 discharging, 2 charging, -1 unknown. Uses the reported state, else input vs output power.
    int ChargeState() const {
        if (stateRaw >= 0 && stateRaw <= 2) return stateRaw;
        if (inWatts < 0 || outWatts < 0) return -1;
        if (inWatts >= outWatts + 10 && percent < 100) return 2;
        if (outWatts >= inWatts + 10) return 1;
        return 0;
    }
    bool Charging() const { return ChargeState() == 2; }
    // Time to full when charging, to empty when discharging; -1 when unknown.
    int RemainMinutes() const {
        int s = ChargeState();
        int m = s == 2 ? chgMinutes : s == 1 ? dsgMinutes : -1;
        return m >= 0 ? m : -1;
    }
};

// Merges a fresh partial reading into what is already known (only fields the new one carries).
// A battery level from a less trustworthy source does not replace one from a better source.
inline void MergeStatus(EcoStatus &into, const EcoStatus &from) {
    if (from.percent >= 0 && from.socRank >= into.socRank) {
        into.percent = from.percent;
        into.precisePercent = from.precisePercent;
        into.socRank = from.socRank;
    }
    if (from.stateRaw >= 0) into.stateRaw = from.stateRaw;
    // Totals and partial figures (e.g. AC only) arrive in separate messages; mixing them would make
    // the charging state flip back and forth, so a less complete source never overwrites a better one.
    if ((from.inWatts >= 0 || from.outWatts >= 0) && from.wattRank >= into.wattRank) {
        if (from.inWatts >= 0) into.inWatts = from.inWatts;
        if (from.outWatts >= 0) into.outWatts = from.outWatts;
        into.wattRank = from.wattRank;
    }
    if (from.hasWatts) { into.batteryWatts = from.batteryWatts; into.hasWatts = true; }
    if (from.chgMinutes != -1) into.chgMinutes = from.chgMinutes;
    if (from.dsgMinutes != -1) into.dsgMinutes = from.dsgMinutes;
    if (from.updatedUnix) into.updatedUnix = from.updatedUnix;
}

// Model name from the serial number prefix ("BK12..." -> "STREAM Pro"); "" when unknown.
std::string ModelFromSerial(const std::string &sn);

} // namespace ecoflow
