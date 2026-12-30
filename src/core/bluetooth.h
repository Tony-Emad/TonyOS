#pragma once
// Bluetooth remote: follows the Bluetooth switch (advertising only while it's
// on), runs remote commands from paired phones and asks the shell to show the
// pairing code and file transfer progress (shell/screens).
// File transfer with the remote page (docs/remote.html), on top of the commands:
//   {"cmd":"files","root":"sd"|"flash","path":""}      -> {"ok":true,"files":[{"name","dir","size"}]}
//   {"cmd":"put","root":..,"path":..,"size":N}          then N bytes on the data characteristic,
//                                                       -> {"event":"put_done","ok":..,"path":..}
//   {"cmd":"get","root":..,"path":..}                   -> {"ok":true,"name":..,"size":N}, then N bytes
// The board can also push a file: {"event":"file","name":..,"size":N}, then N bytes.

#include <cstdint>
#include <functional>
#include <string>

namespace bluetooth {

void start();  // once at boot

struct View {
    std::function<void(uint32_t passkey)> code;  // pairing code to type on the phone, 0 = hide it
    std::function<void(const std::string& title, const std::string& name)> transfer;  // progress card
    std::function<void(int pct)> progress;
    std::function<void()> transfer_done;  // closes the card
};
void set_view(View view);
// Commands that aren't file commands (the shell's remote::run_json)
void set_commands(std::function<std::string(const std::string&)> run);

bool connected();  // a paired device has the remote page open
// Battery: the shell stops advertising while nothing uses Bluetooth. The
// switch stays on; unpaused, the remote is visible again right away.
void set_paused(bool paused);
// Sends a file to the connected device (full-screen progress, a notification when done)
void send_file(const std::string& name, std::string data);

} // namespace bluetooth
