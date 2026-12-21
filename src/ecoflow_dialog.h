#pragma once
#include <windows.h>

// Modal window for one EcoFlow station. index: the station's place in ecoflow::DriverSettings::stations,
// or -1 to add a station; a new station starts with the account of the last one, so only its serial
// number is left to type. Returns true when the stations changed (saved or deleted).
bool ShowEcoFlowStation(HWND owner, int index);
