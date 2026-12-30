#pragma once
// The board's own battery (a 1S Li-ion / LiPo cell added by hand).
// Reads hal::battery_read() every few seconds, smooths it, and decides if a cell is connected at all: with no battery the
// OS shows nothing. Emits events::Event::StatusIcons when what the status bar
// shows changes, and posts one "Battery low" notification per discharge.
// UI thread only.

namespace devbattery {

void start();  // once at boot

bool present();   // a cell is connected
int percent();    // 0..100 (only meaningful while present())
int millivolts(); // smoothed cell voltage
int charging();   // 1 = on the charger (charging or full), 0 = not, -1 = unknown (charger pin not wired)
void set_heavy_load(bool on);  // screen on: the cell sags, so percent compensates
const char* icon();  // status bar icon for the current level / charging state

} // namespace devbattery
