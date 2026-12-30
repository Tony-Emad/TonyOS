#pragma once
// System updates: reads the OTA manifest (OTA_MANIFEST in UPDATE_REPO, see
// tools/make_ota.py) and installs firmware files (download, SD card or web
// upload) with a full-screen progress page (drawn by the shell, shell/screens). A failed install changes nothing, and a new firmware that
// doesn't start properly is rolled back by the bootloader.

#include <functional>
#include <string>

namespace update {

enum class Status { UpToDate, Available, NoReleases, Offline, NeedsToken, Error };

struct Release {
    std::string version;    // "0.2.0"
    std::string notes;      // release notes, shortened
    std::string asset_url;  // firmware download link (.bin.gz or .bin), empty if missing
    std::string sha256;     // of the file as published (hex), checked before installing; "" = not given
};

// Where updates come from. The private repo needs a GitHub token with
// read-only "Contents" access to it (set from the web panel, never backed up).
std::string manifest_url();
bool has_github_token();
void set_github_token(const std::string& token);  // "" removes it
void set_manifest_url(const std::string& url);    // "" = the default

// Runs in the background; `done` is called on the UI thread
void check(std::function<void(Status, const Release&)> done);

// True if version a is newer than b ("0.10.0" > "0.9.3")
bool newer(const std::string& a, const std::string& b);

// Firmware file looked for on the SD card; the compressed one is preferred
constexpr const char* SD_FILE_GZ = "TonyOS/update/tonyos.bin.gz";
constexpr const char* SD_FILE = "TonyOS/update/tonyos.bin";

// Checks a firmware image before anything is written: ESP32-S3 app image
// built from this project. Fills `version` ("0.2.0"), or `error` for the user.
bool inspect(const std::string& image, std::string& version, std::string& error);

// What the full-screen page shows; View::show is called again whenever it changes
struct Page {
    std::string title, note;
    bool bar = true;       // progress bar
    int value = 0;         // bar 0..100
    bool show_pct = true;  // "42%" under the bar
    bool failed = false;   // an OK button that calls dismiss()
};
struct View {
    std::function<void(const Page&)> show;  // opens the page or redraws it
    std::function<void()> close;
};
void set_view(View view);
void dismiss();  // the OK button after a failed install

// Full-screen "Installing..." page; restarts into the new version when done,
// or shows what went wrong (the current version stays installed).
void install(std::string image, const std::string& version);

// Full-screen notice that the computer is about to flash the board: over USB
// (the screen goes dark while the chip is in its bootloader) or over Wi-Fi
// (the upload, then install() takes over with progress). Closes after 90 s if
// nothing happens.
void show_flashing(bool usb);

// A firmware upload the web server already wrote to the other slot (streamed,
// see hal/esp32/web_esp32.cpp): restart into it, or show what went wrong.
void upload_installed(const std::string& version);
void upload_failed(const std::string& error);

// Downloads the release's firmware over Wi-Fi straight into the other app
// slot (streamed: never the whole image in memory), checks its SHA-256 and the
// image, then restarts into it. Progress and errors show on the full-screen page.
void install_release(const Release& r);
// Called before a download starts: the shell frees internal RAM (Bluetooth
// links, background apps). The download needs a 12 KB internal block plus
// Wi-Fi / TLS buffers, and failed with "low memory" without this.
void set_before_download(std::function<void()> fn);
bool installing();  // an install is running (the shell keeps Bluetooth paused)

// Same from the SD card (SD_FILE_GZ, else SD_FILE)
void install_sd();

// Once per power-on: confirm a freshly installed firmware after it has run
// for a while, or tell the user an update was rolled back.
void boot_check();

} // namespace update
