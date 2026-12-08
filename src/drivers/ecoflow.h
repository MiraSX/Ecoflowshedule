#pragma once
// EcoFlow power stations (STREAM series and older models) read from the EcoFlow cloud: they have
// no USB / Bluetooth link to the PC, so this driver is configured with an account instead of found
// by device id. Off until the user enters credentials ("EcoFlow station..." in the menu).
#include <windows.h>

#include <string>

#include "ecoflow_protocol.h"

namespace ecoflow {

struct DriverSettings {
    EcoConfig eco;
    bool log = false; // %LOCALAPPDATA%\WirelessBattery\ecoflow.log (never holds passwords or keys)
};

DriverSettings LoadDriverSettings();
// Saves (passwords and keys encrypted with DPAPI) and restarts the connection; empty serial = off.
void SaveDriverSettings(const DriverSettings& s);
std::wstring LogPath();

// Called (from a background thread) when the level or charging state changed, so the app can
// poll right away instead of waiting for its next interval.
void SetChangeCallback(void (*callback)());
void Shutdown();

}  // namespace ecoflow
