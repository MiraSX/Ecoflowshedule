#pragma once
// EcoFlow power stations (STREAM series and older models) read from the EcoFlow cloud: they have
// no USB / Bluetooth link to the PC, so this driver is configured with an account instead of found
// by device id. Off until the user adds a station ("EcoFlow" -> "Add EcoFlow station..." in the menu).
#include <windows.h>

#include <string>
#include <vector>

#include "ecoflow_protocol.h"

namespace ecoflow {

// Any number of stations, each with its own way in (usually the same account for all of them).
struct DriverSettings {
    std::vector<EcoConfig> stations;
    bool log = false; // %LOCALAPPDATA%\WirelessBattery\ecoflow-<serial>.log (never holds passwords or keys)
};

DriverSettings LoadDriverSettings();
// Saves (passwords and keys encrypted with DPAPI) and reconnects the stations that changed.
void SaveDriverSettings(const DriverSettings& s);
std::wstring LogPath(const std::string& serial);

// Called (from a background thread) when the level or charging state changed, so the app can
// poll right away instead of waiting for its next interval.
void SetChangeCallback(void (*callback)());
void Shutdown();

}  // namespace ecoflow
