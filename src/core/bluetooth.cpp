#include "core/bluetooth.h"
#include "config.h"
#include "core/events.h"
#include "core/json.h"
#include "core/logs.h"
#include "core/notify.h"
#include "core/settings.h"
#include "fonts/fonts.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>

namespace {

int running = -1;  // -1 = not decided yet
bool paused = false;
bluetooth::View view;
std::function<std::string(const std::string&)> commands;

void show_code(uint32_t key) {  // 0 = pairing finished or cancelled
    if (view.code) view.code(key);
}

// ---------- File transfer ----------

constexpr size_t FILE_MAX = 2 * 1024 * 1024;  // whole file is held in PSRAM while it moves

std::string ok(const std::string& extra = "") { return "{\"ok\":true" + (extra.empty() ? "" : "," + extra) + "}"; }
std::string fail(const std::string& error) { return "{\"ok\":false,\"error\":" + json::quote(error) + "}"; }

std::string base_name(const std::string& path) {
    size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// "a/b.txt" inside the storage root; no "..", no leading "/"
bool clean_path(std::string& path) {
    while (!path.empty() && path[0] == '/') path.erase(0, 1);
    while (!path.empty() && path.back() == '/') path.pop_back();
    size_t at = 0;
    while (at <= path.size()) {
        size_t end = path.find('/', at);
        if (end == std::string::npos) end = path.size();
        if (path.compare(at, end - at, "..") == 0 && end - at == 2) return false;
        at = end + 1;
    }
    return true;
}

void close_transfer() {
    if (view.transfer_done) view.transfer_done();
}

void show_transfer(const std::string& title, const std::string& name) {
    if (view.transfer) view.transfer(title, name);
}

void transfer_progress(int pct) {
    if (view.progress) view.progress(pct);
}

// A file coming in from the connected device
struct Upload {
    bool sd;
    std::string path;
    size_t size;
    std::string data;
    int last_pct = -1;
};
std::unique_ptr<Upload> upload;

void finish_upload() {
    std::unique_ptr<Upload> u = std::move(upload);
    bool done = u->sd ? hal::sd_write(u->path.c_str(), u->data) : hal::data_write(u->path.c_str(), u->data);
    close_transfer();
    hal::bt_notify("{\"event\":\"put_done\",\"ok\":" + std::string(done ? "true" : "false") +
                   ",\"path\":" + json::quote(u->path) + "}");
    logs::add("bt", "received %s (%u bytes)%s", u->path.c_str(), (unsigned)u->size, done ? "" : ": write failed");
    notify::post("Bluetooth", ICON_BLUETOOTH, 0x3F8EC9, done ? "File received" : "Couldn't save the file",
                 u->path + (u->sd ? " on the SD card" : " in internal storage"));
}

void on_data(const std::string& chunk) {
    if (!upload) return;
    upload->data.append(chunk, 0, std::min(chunk.size(), upload->size - upload->data.size()));
    int pct = upload->size ? (int)(upload->data.size() * 100 / upload->size) : 100;
    if (pct != upload->last_pct) {
        upload->last_pct = pct;
        transfer_progress(pct);
    }
    if (upload->data.size() >= upload->size) finish_upload();
}

void start_send(const std::string& title, const std::string& name, std::string data) {
    show_transfer(title, name);
    hal::bt_send(std::move(data), transfer_progress, [name](bool done) {
        close_transfer();
        logs::add("bt", "sent %s%s", name.c_str(), done ? "" : ": failed");
        if (!done) notify::post("Bluetooth", ICON_BLUETOOTH, 0x3F8EC9, "Couldn't send the file", name + ": the device disconnected.");
    });
}

// File commands from the remote page; anything else goes to the shared remote commands
std::string other_command(const std::string& text) { return commands ? commands(text) : fail("not ready"); }

std::string run_command(const std::string& text) {
    std::map<std::string, std::string> c;
    if (!json::parse(text, c)) return other_command(text);
    const std::string& cmd = c["cmd"];
    if (cmd != "files" && cmd != "put" && cmd != "get") return other_command(text);

    bool sd = c["root"] != "flash";
    std::string path = c["path"];
    if (!clean_path(path)) return fail("bad path");
    if (sd && !hal::sd_present()) return fail("no SD card");

    if (cmd == "files") {
        auto list = sd ? hal::sd_list(path.c_str()) : hal::data_list(path.c_str());
        std::string out;
        for (size_t i = 0; i < list.size() && i < 200; i++) {
            const auto& f = list[i];
            out += std::string(out.empty() ? "" : ",") + "{\"name\":" + json::quote(f.name) +
                   ",\"dir\":" + (f.dir ? "true" : "false") + ",\"size\":" + std::to_string(f.size) + "}";
        }
        return ok("\"files\":[" + out + "]");
    }
    if (path.empty()) return fail("path needed");
    if (cmd == "put") {
        size_t size = std::strtoul(c["size"].c_str(), nullptr, 10);
        if (size > FILE_MAX) return fail("files up to 2 MB");
        upload.reset(new Upload{sd, path, size, {}});
        upload->data.reserve(size);
        show_transfer("Receiving file", path);
        if (size == 0) finish_upload();
        return ok();
    }
    // get
    std::string data;
    if (!(sd ? hal::sd_read(path.c_str(), data) : hal::data_read(path.c_str(), data))) return fail("not found");
    if (data.size() > FILE_MAX) return fail("files up to 2 MB");
    std::string reply = ok("\"name\":" + json::quote(base_name(path)) + ",\"size\":" + std::to_string(data.size()));
    // Stream after the reply has gone out
    auto* job = new std::pair<std::string, std::string>(base_name(path), std::move(data));
    lv_async_call([](void* arg) {
        std::unique_ptr<std::pair<std::string, std::string>> j((std::pair<std::string, std::string>*)arg);
        start_send("Sending file", j->first, std::move(j->second));
    }, job);
    return reply;
}

void follow_switch() {
    int want = settings::bt() && !paused;
    if (want == running) return;
    running = want;
    if (want) {
        hal::bt_on_data(on_data);
        hal::bt_start(OS_NAME, run_command, [](uint32_t key) {
            if (!key && upload && !hal::bt_connected()) {  // disconnected mid-upload
                upload.reset();
                close_transfer();
            }
            show_code(key);
        });
        logs::add("bt", "remote on, visible as " OS_NAME);
    } else {
        hal::bt_stop();
        show_code(0);
        logs::add("bt", paused && settings::bt() ? "remote paused to save battery" : "remote off");
    }
}

} // namespace

void bluetooth::start() {
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        events::subscribe(events::Event::StatusIcons, follow_switch);  // the Bluetooth switch emits this
    }
    follow_switch();
}

void bluetooth::set_view(View v) { view = std::move(v); }

void bluetooth::set_commands(std::function<std::string(const std::string&)> run) { commands = std::move(run); }

bool bluetooth::connected() { return hal::bt_connected(); }

void bluetooth::set_paused(bool p) {
    if (p == paused) return;
    paused = p;
    follow_switch();
}

void bluetooth::send_file(const std::string& name, std::string data) {
    hal::bt_notify("{\"event\":\"file\",\"name\":" + json::quote(name) + ",\"size\":" + std::to_string(data.size()) + "}");
    start_send("Sending file", name, std::move(data));
}
