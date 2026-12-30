// TonyX link in the simulator. The simulator has no Bluetooth, so the
// same fragments go over TCP on 127.0.0.1:47461 (loopback only), one client.
// Each packet: u16 length (LE, channel + fragment), u8 channel, fragment.
// Channels: 0 telemetry, 1 response (from the Mac), 2 command, 3 status (to it).
// TonyX for Mac connects here when "Simulator" is chosen as its transport.
#include "hal/hal.h"
#include "hal/sim/sim.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>

namespace {

constexpr int PORT = 47461;
constexpr size_t FRAGMENT = 244;  // like a 247-byte ATT MTU on the board

std::mutex mtx;
int client = -1;  // under mtx
std::string status_value(4, '\0');
std::atomic<bool> enabled{false};
std::atomic<uint32_t> generation{0};  // bumped by ph_stop: callbacks of the old run are dropped
std::function<void(hal::PhChannel, const std::string&)> on_rx;  // UI thread only
std::function<void(bool)> on_state;

bool send_packet(int fd, uint8_t channel, const std::string& data) {
    std::string pkt;
    uint16_t len = (uint16_t)(data.size() + 1);
    pkt += (char)(len & 0xFF);
    pkt += (char)(len >> 8);
    pkt += (char)channel;
    pkt += data;
    size_t at = 0;
    while (at < pkt.size()) {
        ssize_t n = send(fd, pkt.data() + at, pkt.size() - at, 0);
        if (n <= 0) return false;
        at += (size_t)n;
    }
    return true;
}

bool read_all(int fd, void* buf, size_t len) {
    size_t at = 0;
    while (at < len) {
        ssize_t n = recv(fd, (char*)buf + at, len - at, 0);
        if (n <= 0) return false;
        at += (size_t)n;
    }
    return true;
}

void serve(int fd, uint32_t gen) {
    sim::post([gen] { if (gen == generation && on_state) on_state(true); });
    while (true) {
        uint8_t head[2];
        if (!read_all(fd, head, 2)) break;
        uint16_t len = (uint16_t)(head[0] | head[1] << 8);
        if (len < 1 || len > 1024) break;  // not our protocol
        std::string pkt(len, '\0');
        if (!read_all(fd, pkt.data(), len)) break;
        uint8_t ch = (uint8_t)pkt[0];
        if (ch > 1 || len - 1 > FRAGMENT + 3) continue;
        std::string frag = pkt.substr(1);
        sim::post([gen, ch, frag] {
            if (gen == generation && on_rx) on_rx((hal::PhChannel)ch, frag);
        });
    }
    {
        std::lock_guard<std::mutex> g(mtx);
        if (client == fd) client = -1;
    }
    close(fd);
    sim::post([gen] { if (gen == generation && on_state) on_state(false); });
}

void listen_once() {
    static bool started = false;
    if (started) return;
    started = true;
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // never reachable from the network
    if (bind(sock, (sockaddr*)&addr, sizeof(addr)) != 0 || listen(sock, 2) != 0) {
        printf("[tonyx] can't listen on 127.0.0.1:%d\n", PORT);
        close(sock);
        return;
    }
    std::thread([sock] {
        while (true) {
            int fd = accept(sock, nullptr, nullptr);
            if (fd < 0) continue;
            int on = 1;
            setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
            {
                std::lock_guard<std::mutex> g(mtx);
                if (!enabled || client >= 0) {  // off, or a Mac is already here
                    close(fd);
                    continue;
                }
                client = fd;
                send_packet(fd, 3, status_value);
            }
            uint32_t gen = generation;
            std::thread(serve, fd, gen).detach();
        }
    }).detach();
}

int current() {
    std::lock_guard<std::mutex> g(mtx);
    return client;
}

} // namespace

void hal::ph_start(const char*, std::function<void(PhChannel, const std::string&)> rx, std::function<void(bool)> state,
                   std::function<void(uint32_t)>) {
    on_rx = std::move(rx);
    on_state = std::move(state);
    enabled = true;
    listen_once();
}

void hal::ph_stop() {
    enabled = false;
    generation++;
    ph_disconnect();
}

void hal::ph_disconnect() {
    std::lock_guard<std::mutex> g(mtx);
    if (client >= 0) shutdown(client, SHUT_RDWR);  // its thread closes it and reports
}

bool hal::ph_connected() { return current() >= 0; }

std::string hal::ph_peer() { return current() >= 0 ? "simulator" : ""; }

size_t hal::ph_max_fragment() { return FRAGMENT; }

bool hal::ph_notify(const std::string& fragment) {
    std::lock_guard<std::mutex> g(mtx);
    return client >= 0 && fragment.size() <= FRAGMENT && send_packet(client, 2, fragment);
}

void hal::ph_set_status(const std::string& bytes) {
    std::lock_guard<std::mutex> g(mtx);
    status_value = bytes;
    if (client >= 0) send_packet(client, 3, bytes);
}
