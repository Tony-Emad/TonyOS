#pragma once
// Full-screen system pages that services ask for: the alarm ringing page
// (core/clocksvc), the Bluetooth pairing code and file transfer card
// (core/bluetooth) and the update progress page (core/update). They live on
// lv_layer_top above every screen.

namespace screens {

void install();  // once at boot, before the services start: gives them their views

} // namespace screens
