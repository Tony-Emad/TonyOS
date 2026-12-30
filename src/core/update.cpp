#include "core/update.h"
#include "config.h"
#include "core/json.h"
#include "core/logs.h"
#include "core/network.h"
#include "core/settings.h"
#include "core/notify.h"
#include "fonts/fonts.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <cstring>

#include <cstdlib>
#include <map>
#include <memory>
#include <vector>

namespace {

std::vector<int> parts(const std::string& v) {
    std::vector<int> out;
    size_t i = (!v.empty() && (v[0] == 'v' || v[0] == 'V')) ? 1 : 0;
    while (i < v.size()) {
        out.push_back(std::atoi(v.c_str() + i));
        size_t dot = v.find('.', i);
        if (dot == std::string::npos) break;
        i = dot + 1;
    }
    return out;
}

} // namespace

bool update::newer(const std::string& a, const std::string& b) {
    std::vector<int> x = parts(a), y = parts(b);
    for (size_t i = 0; i < x.size() || i < y.size(); i++) {
        int p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p > q;
    }
    return false;
}

namespace {

constexpr const char* GITHUB_API = "https://api.github.com/";

std::string contents_url(const std::string& path) {
    return std::string(GITHUB_API) + "repos/" UPDATE_REPO "/contents/" + path + "?ref=" OTA_BRANCH;
}

// GitHub API: raw file contents, with the token for the private repo
hal::Headers auth_for(const std::string& url) {
    if (url.compare(0, strlen(GITHUB_API), GITHUB_API) != 0) return {};
    hal::Headers h = {{"Accept", "application/vnd.github.raw"}, {"X-GitHub-Api-Version", "2022-11-28"}};
    std::string token = settings::get(settings::key::gh_token, "");
    if (!token.empty()) h.push_back({"Authorization", "Bearer " + token});
    return h;
}

// "file" in the manifest is a path in the repo (default manifest) or next to the manifest (custom URL)
std::string resolve(const std::string& manifest, const std::string& file) {
    if (file.compare(0, 8, "https://") == 0 || file.compare(0, 7, "http://") == 0) return file;
    if (manifest.compare(0, strlen(GITHUB_API), GITHUB_API) == 0) return contents_url(file);
    size_t q = manifest.find('?');
    std::string base = manifest.substr(0, q);
    return base.substr(0, base.rfind('/') + 1) + file;
}

} // namespace

std::string update::manifest_url() {
    std::string custom = settings::get(settings::key::ota_url, "");
    return custom.empty() ? contents_url(OTA_MANIFEST) : custom;
}

bool update::has_github_token() { return !settings::get(settings::key::gh_token, "").empty(); }
void update::set_github_token(const std::string& token) { settings::set(settings::key::gh_token, token); }
void update::set_manifest_url(const std::string& url) { settings::set(settings::key::ota_url, url); }

void update::check(std::function<void(Status, const Release&)> done) {
    std::string url = manifest_url();
    if (!network::url_allowed(url)) {  // e.g. an old http:// address on the internet
        logs::add("update", "manifest URL refused (needs https://): %s", url.c_str());
        return done(Status::Error, Release{});
    }
    // Every answer goes to the log: the screen only shows it in Settings
    auto report = [done = std::move(done)](Status s, const Release& r) {
        static const char* names[] = {"up to date", "available", "nothing published", "offline", "needs a GitHub token",
                                      "unexpected answer"};
        logs::add("update", "check: %s%s%s", names[(int)s], r.version.empty() ? "" : " ", r.version.c_str());
        done(s, r);
    };
    hal::http_get(url, [url, done = std::move(report)](int status, std::string body) {
        Release r;
        if (status != 0 && status != 200) logs::add("update", "manifest answered %d", status);
        if (status == 0) return done(Status::Offline, r);
        bool github = url.compare(0, strlen(GITHUB_API), GITHUB_API) == 0;
        // A private repo answers 404 (not 401) to a missing or wrong token
        if (github && (status == 401 || status == 403 || (status == 404 && !has_github_token())))
            return done(Status::NeedsToken, r);
        if (status == 404) return done(Status::NoReleases, r);
        if (status != 200) return done(Status::Error, r);

        // {"version":"0.2.0","file":"ota/tonyos.bin.gz","notes":"...","size":1218845,"sha256":"..."}
        std::map<std::string, std::string> m;
        if (!json::parse(body, m) || m["version"].empty()) return done(Status::Error, r);
        r.version = m["version"];
        if (r.version[0] == 'v' || r.version[0] == 'V') r.version.erase(0, 1);
        r.notes = m["notes"];
        if (r.notes.size() > 280) r.notes = r.notes.substr(0, 277) + "...";
        std::string file = !m["url"].empty() ? m["url"] : m["file"];
        if (!file.empty()) r.asset_url = resolve(url, file);
        r.sha256 = m["sha256"];
        done(newer(r.version, OS_VERSION) ? Status::Available : Status::UpToDate, r);
    }, auth_for(url));
}

// ---------- Installing ----------

namespace {

constexpr const char* KEY_PENDING = "ota_pending";  // version being installed, until it confirms
constexpr uint32_t CONFIRM_AFTER_MS = 30000;        // new firmware must run this long first

// ESP-IDF app image layout (esp_image_header_t, then esp_app_desc_t after the first segment header)
constexpr uint8_t IMAGE_MAGIC = 0xE9;
constexpr size_t CHIP_ID_AT = 12;
constexpr uint16_t CHIP_ESP32S3 = 9;
constexpr size_t APP_DESC_AT = 32;
constexpr uint32_t APP_DESC_MAGIC = 0xABCD5432;
constexpr size_t VERSION_AT = APP_DESC_AT + 16, NAME_AT = APP_DESC_AT + 48;
constexpr const char* PROJECT = "tonyos";

uint32_t le32(const std::string& s, size_t at) {
    return (uint8_t)s[at] | (uint8_t)s[at + 1] << 8 | (uint8_t)s[at + 2] << 16 | (uint32_t)(uint8_t)s[at + 3] << 24;
}

std::string field(const std::string& s, size_t at) {  // 32-byte zero-padded string
    return std::string(s.c_str() + at, strnlen(s.c_str() + at, 32));
}

update::View view;
update::Page page;
bool page_open = false;
bool is_installing = false;  // writing flash: a second install must wait
std::function<void()> before_download;
constexpr uint32_t FREE_WAIT_MS = 1500;  // dropped Bluetooth links free their buffers

void draw() {
    page_open = true;
    if (view.show) view.show(page);
}

void open_page(const std::string& title, const std::string& note) {
    page = {};
    page.title = title;
    page.note = note;
    draw();
}

void close_page() {
    if (!page_open) return;
    page_open = false;
    if (view.close) view.close();
}

void failed(const std::string& error) {
    logs::add("update", "install failed: %s", error.c_str());
    is_installing = false;
    settings::set(KEY_PENDING, "");
    page.title = "Update failed";
    page.bar = false;
    page.note = error + "\nNothing changed: your current version is still installed.";
    page.failed = true;
    draw();
}

} // namespace

bool update::inspect(const std::string& img, std::string& version, std::string& error) {
    if (img.size() < 1024 || (uint8_t)img[0] != IMAGE_MAGIC || le32(img, APP_DESC_AT) != APP_DESC_MAGIC) {
        error = "This isn't a firmware file.";
        return false;
    }
    if (((uint8_t)img[CHIP_ID_AT] | (uint8_t)img[CHIP_ID_AT + 1] << 8) != CHIP_ESP32S3) {
        error = "This firmware is for a different chip.";
        return false;
    }
    if (field(img, NAME_AT) != PROJECT) {
        error = "This firmware isn't " OS_NAME ".";
        return false;
    }
    version = field(img, VERSION_AT);
    if (!version.empty() && version[0] == 'v') version.erase(0, 1);
    return true;
}

void update::set_view(View v) { view = std::move(v); }

void update::dismiss() { close_page(); }

void update::show_flashing(bool usb) {
    if (page_open || is_installing) return;
    if (usb) {
        open_page("Flashing over USB", "Don't unplug the cable. The screen goes dark for a moment, then " OS_NAME " restarts.");
        page.bar = false;
        draw();
    } else {
        open_page("Receiving update", "Sent from the computer over Wi-Fi. Don't turn off the device.");
        page.show_pct = false;
        draw();
    }
    // The computer gave up (cable pulled, upload failed): don't leave the notice up forever
    lv_timer_t* t = lv_timer_create([](lv_timer_t*) {
        if (!is_installing) close_page();
    }, 90000, nullptr);
    lv_timer_set_repeat_count(t, 1);
}

void update::upload_installed(const std::string& version) {
    is_installing = true;
    logs::add("update", "uploaded %s over Wi-Fi", version.c_str());
    settings::set(KEY_PENDING, version);
    open_page("Installed " OS_NAME " " + version, "Restarting into the new version...");
    page.value = 100;
    draw();
    lv_timer_t* t = lv_timer_create([](lv_timer_t*) { hal::restart(); }, 1500, nullptr);  // after the reply
    lv_timer_set_repeat_count(t, 1);
}

void update::upload_failed(const std::string& error) {
    if (!page_open) open_page("Receiving update", "");
    failed(error);
}

void update::install(std::string image, const std::string& version) {
    if (is_installing) return;
    is_installing = true;
    page.title = "Installing " OS_NAME " " + version;
    page.note = "Don't turn off the device.";
    page.bar = page.show_pct = true;
    page.failed = false;
    draw();
    logs::add("update", "installing %s (%u bytes)", version.c_str(), (unsigned)image.size());
    settings::set(KEY_PENDING, version);
    hal::ota_install(std::move(image), [](int pct) {
        if (!page_open) return;
        page.value = pct;
        draw();
    }, [](bool ok, std::string error) {
        if (!page_open) return;
        if (!ok) return failed(error);
        page.note = "Restarting into the new version...";
        draw();
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) {
            close_page();
            hal::restart();
        }, 1500, nullptr);
        lv_timer_set_repeat_count(t, 1);
    });
}

namespace {

lv_timer_t* creep = nullptr;  // moves the bar slowly while the size isn't known

void stop_creep() {
    if (creep) lv_timer_delete(creep);
    creep = nullptr;
}

// Source -> other app slot, streamed by the HAL; restarts into it when done
void stream(const std::string& source, const hal::Headers& headers, const std::string& sha256,
            const std::string& expect) {
    is_installing = true;
    page.bar = true;
    page.show_pct = false;
    page.value = 0;
    page.failed = false;
    draw();
    stop_creep();
    creep = lv_timer_create([](lv_timer_t*) {
        if (!page_open || page.value >= 30) return;
        page.value++;
        draw();
    }, 1000, nullptr);
    hal::ota_install_stream(source, headers, sha256, [](int pct) {
        if (pct <= 0) return;
        stop_creep();  // real progress from here
        if (!page_open) return;
        page.show_pct = true;
        page.value = pct;
        draw();
    }, [expect](bool ok, std::string error, std::string version) {
        stop_creep();
        if (!ok) return failed(error);
        // The new slot is selected now: restart even if the page was closed
        if (!expect.empty() && version != expect)
            logs::add("update", "release %s contains %s", expect.c_str(), version.c_str());
        logs::add("update", "installed %s", version.c_str());
        settings::set(KEY_PENDING, version);
        page.title = "Installed " OS_NAME " " + version;
        page.note = "Restarting into the new version...";
        page.show_pct = true;
        page.value = 100;
        draw();
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) {
            close_page();
            hal::restart();
        }, 1500, nullptr);
        lv_timer_set_repeat_count(t, 1);
    });
}

} // namespace

void update::install_release(const Release& r) {
    if (page_open || is_installing) return;
    open_page("Downloading " OS_NAME " " + r.version, "Keep Wi-Fi on. This takes about a minute.");
    if (r.asset_url.empty()) return failed("The update manifest doesn't say where the firmware file is.");
    if (!network::url_allowed(r.asset_url)) return failed("The download link isn't safe: it must start with https://.");
    if (r.sha256.empty()) logs::add("update", "the manifest has no sha256: the file can't be checked");
    is_installing = true;  // from now: the shell keeps Bluetooth paused
    if (before_download) before_download();
    // Give the freed memory a moment, then start
    auto* rel = new Release(r);
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        std::unique_ptr<Release> r((Release*)lv_timer_get_user_data(t));
        hal::MemInfo m = hal::mem_info();
        logs::add("update", "downloading %s (internal RAM %u free, largest block %u)", r->asset_url.c_str(),
                  (unsigned)m.internal_free, (unsigned)m.largest_block);
        stream(r->asset_url, auth_for(r->asset_url), r->sha256, r->version);
    }, FREE_WAIT_MS, rel);
    lv_timer_set_repeat_count(t, 1);
}

void update::set_before_download(std::function<void()> fn) { before_download = std::move(fn); }

bool update::installing() { return is_installing; }

void update::install_sd() {
    if (page_open || is_installing) return;
    const char* file = hal::sd_exists(SD_FILE_GZ) ? SD_FILE_GZ : SD_FILE;
    open_page("Installing from the SD card", "Don't turn off the device or take out the card.");
    logs::add("update", "installing from the SD card: %s", file);
    stream(std::string("sd:") + file, {}, "", "");
}

void update::boot_check() {
    static bool done = false;  // os::start() also runs for "Restart" in Settings
    if (done) return;
    done = true;
    std::string problem = hal::boot_problem();
    if (!problem.empty()) {
        logs::add("os", "restarted after: %s", problem.c_str());
        notify::post("System", ICON_INFO, 0xD0548E, OS_NAME " restarted unexpectedly",
                     "Cause: " + problem + ". Details are in Settings > Developer options > Logs.");
    }
    std::string pending = settings::get(KEY_PENDING, "");

    if (hal::ota_unconfirmed()) {
        // New firmware: keep it once it has run for a while. A crash, hang or
        // power cut before then makes the bootloader go back to the old one.
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) {
            hal::ota_confirm();
            settings::set(KEY_PENDING, "");
            logs::add("update", "now running %s", OS_VERSION);
            notify::post("System", ICON_SYSTEM_UPDATE, 0x3E9B5F, "Updated to " OS_NAME " " OS_VERSION,
                         "The update was installed.");
        }, CONFIRM_AFTER_MS, nullptr);
        lv_timer_set_repeat_count(t, 1);
        return;
    }
    if (!pending.empty() && pending != OS_VERSION) {
        // We were installing `pending` but are running the old version again
        logs::add("update", "%s didn't start, rolled back to %s", pending.c_str(), OS_VERSION);
        notify::post("System", ICON_SYSTEM_UPDATE, 0xD0548E, "Update failed",
                     OS_NAME " " + pending + " didn't start properly, so " OS_VERSION " was restored.");
    }
    settings::set(KEY_PENDING, "");
}

