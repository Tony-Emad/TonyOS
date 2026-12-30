#pragma once
// Counts what ran (Wi-Fi scan, HTTPS request, Bluetooth connect...) between two
// hal::mem_activity() calls, so a drop in internal RAM can be matched to the
// work that happened meanwhile. Callable from any task.

namespace esp32 {

// `what` must be a string literal (only the pointer is kept)
void mem_note(const char* what);

} // namespace esp32
