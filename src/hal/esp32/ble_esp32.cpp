// Bluetooth LE for the ESP32 (NimBLE). Two roles on one host:
// - Remote (peripheral, 1 connection):
// One service with a command characteristic (the phone writes a JSON command
// and gets the reply as notifications, split to fit the MTU, and on read) and
// a data characteristic for file transfer (raw chunks both ways). Writes need an
// encrypted link with MITM protection, so a phone must pair first by typing
// the 6-digit passkey TonyOS shows. Bonds are kept in NVS.
// - TonyX (peripheral, 1 more connection): a second service for the
// Mac companion (docs/tonyx/PROTOCOL.md). Links get their role from the
// characteristic they use first, so the remote and the Mac can both be on.
// - Observer: a scan of the devices nearby.
#include "hal/hal.h"
#include "hal/esp32/ui_queue.h"
#include "hal/esp32/mem_trace.h"
#include "lvgl.h"

// Standard headers first: NimBLE defines min() / max() macros
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#undef min
#undef max

extern "C" void ble_store_config_init(void);

namespace {

using esp32::post_to_ui;

const char* TAG = "ble";

// hal::BT_SERVICE_UUID / BT_COMMAND_UUID, bytes in little-endian order
constexpr uint8_t SERVICE_UUID[16] = {0x53, 0x4f, 0x79, 0x6e, 0x6f, 0x54, 0x7c, 0x9a,
                                      0x3a, 0x4b, 0x1f, 0x5e, 0x01, 0x00, 0x6f, 0x7a};
constexpr uint8_t COMMAND_UUID[16] = {0x53, 0x4f, 0x79, 0x6e, 0x6f, 0x54, 0x7c, 0x9a,
                                      0x3a, 0x4b, 0x1f, 0x5e, 0x02, 0x00, 0x6f, 0x7a};
constexpr uint8_t DATA_UUID[16] = {0x53, 0x4f, 0x79, 0x6e, 0x6f, 0x54, 0x7c, 0x9a,
                                   0x3a, 0x4b, 0x1f, 0x5e, 0x03, 0x00, 0x6f, 0x7a};

// TonyX: 7a6f0101 (service), 0102 telemetry, 0103 command, 0104 response, 0105 status
constexpr uint8_t PH_UUID_BASE[16] = {0x53, 0x4f, 0x79, 0x6e, 0x6f, 0x54, 0x7c, 0x9a,
                                      0x3a, 0x4b, 0x1f, 0x5e, 0x00, 0x01, 0x6f, 0x7a};

ble_uuid128_t service_uuid, command_uuid, data_uuid;
ble_uuid128_t ph_uuid[5];  // service, telemetry, command, response, status
ble_gatt_chr_def chrs[3];
ble_gatt_chr_def ph_chrs[5];
ble_gatt_svc_def svcs[3];
uint16_t command_handle = 0, data_handle = 0;
uint16_t ph_telemetry_handle = 0, ph_command_handle = 0, ph_response_handle = 0, ph_status_handle = 0;
std::atomic<bool> sending{false};

// Set on the UI task, read by the NimBLE host task
std::mutex lock;
bool inited = false;
bool synced = false;
bool running = false;  // the remote is on
uint16_t conn = BLE_HS_CONN_HANDLE_NONE;  // the remote's link (the one that uses its service)
// TonyX
bool ph_running = false;
uint16_t ph_conn = BLE_HS_CONN_HANDLE_NONE;  // the Mac's link
std::string ph_name, ph_status_value = std::string(4, '\0');
std::function<void(hal::PhChannel, const std::string&)> ph_rx;
std::function<void(bool)> ph_state;
std::function<void(uint32_t)> ph_passkey;
std::vector<uint16_t> peripherals;  // every link where we are the peripheral
uint8_t own_addr_type = 0;
std::string device_name, last_reply;
std::function<std::string(const std::string&)> on_command;
std::function<void(uint32_t)> on_passkey;
std::function<void(const std::string&)> on_data;

std::string addr_text(const ble_addr_t& a) {
    char buf[18];
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", a.val[5], a.val[4], a.val[3], a.val[2], a.val[1],
             a.val[0]);
    return buf;
}

int gap_event(ble_gap_event* e, void*);

// The GAP name: the TonyX name while TonyX is on, else the remote's
std::string gap_name() {
    std::lock_guard<std::mutex> g(lock);
    return ph_running && !ph_name.empty() ? ph_name : device_name.empty() ? "TonyOS" : device_name;
}

void advertise() {
    bool remote, tonyx;
    std::string name;
    {
        std::lock_guard<std::mutex> g(lock);
        remote = running;
        tonyx = ph_running;
        if ((!remote && !tonyx) || !synced) return;
        // One link per role: room left for whoever isn't connected yet
        size_t room = (remote ? 1 : 0) + (tonyx ? 1 : 0);
        if (peripherals.size() >= room) return;
        name = tonyx && !ph_name.empty() ? ph_name : device_name;
    }
    ble_hs_adv_fields f = {};
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    // The remote page filters on its service UUID, so it stays in the packet
    f.uuids128 = remote ? &service_uuid : &ph_uuid[0];
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    if (!tonyx) {  // exactly as before TonyX existed
        f.name = (const uint8_t*)name.c_str();
        f.name_len = name.size();
        f.name_is_complete = 1;
    }
    if (ble_gap_adv_set_fields(&f) != 0) return;
    if (tonyx) {
        // "TonyX" doesn't fit next to a 128-bit UUID: it goes in the scan response
        ble_hs_adv_fields rsp = {};
        rsp.name = (const uint8_t*)name.c_str();
        rsp.name_len = name.size();
        rsp.name_is_complete = 1;
        if (ble_gap_adv_rsp_set_fields(&rsp) != 0) return;
    }
    ble_gap_adv_params p = {};
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    ble_gap_adv_start(own_addr_type, nullptr, BLE_HS_FOREVER, &p, gap_event, nullptr);
}

uint16_t current_conn() {
    std::lock_guard<std::mutex> g(lock);
    return conn;
}

size_t chunk_size(uint16_t c) { return std::max<int>(ble_att_mtu(c), 23) - 3; }

// Sends `len` bytes as notifications of at most MTU - 3 bytes each. Waits
// (briefly) when NimBLE runs out of buffers. False if the link drops.
bool notify_all(uint16_t handle, const char* data, size_t len, const std::function<void(size_t)>& sent = nullptr) {
    size_t off = 0;
    int stalls = 0;
    while (off < len) {
        uint16_t c = current_conn();
        if (c == BLE_HS_CONN_HANDLE_NONE) return false;
        size_t n = std::min(chunk_size(c), len - off);
        os_mbuf* om = ble_hs_mbuf_from_flat(data + off, n);
        if (!om || ble_gatts_notify_custom(c, handle, om) != 0) {  // the mbuf is freed either way
            if (++stalls > 500) return false;                      // ~5 s without progress
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        stalls = 0;
        off += n;
        if (sent) sent(off);
    }
    return true;
}

// Long replies (status, file lists) arrive in pieces; the page joins them
// until the JSON is complete
void notify_reply(uint16_t, const std::string& text) { notify_all(command_handle, text.data(), text.size()); }

int on_data_access(uint16_t, uint16_t, ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > 512) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    std::string chunk(len, '\0');
    uint16_t got = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, chunk.data(), len, &got) != 0) return BLE_ATT_ERR_UNLIKELY;
    chunk.resize(got);
    post_to_ui([chunk = std::move(chunk)] {
        if (on_data) on_data(chunk);
    });
    return 0;
}

struct SendJob {
    std::string data;
    std::function<void(int)> progress;
    std::function<void(bool)> done;
};

void send_task(void* arg) {
    auto* job = (SendJob*)arg;
    int last = -1;
    size_t total = job->data.size();
    bool ok = notify_all(data_handle, job->data.data(), total, [job, total, &last](size_t off) {
        int pct = (int)(off * 100 / total);
        if (pct / 5 == last) return;
        last = pct / 5;
        post_to_ui([fn = job->progress, pct] { if (fn) fn(pct); });
    });
    post_to_ui([fn = std::move(job->done), ok] { if (fn) fn(ok); });
    delete job;
    sending = false;
    vTaskDeleteWithCaps(nullptr);
}

int on_access(uint16_t c, uint16_t, ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        std::lock_guard<std::mutex> g(lock);
        return os_mbuf_append(ctxt->om, last_reply.data(), last_reply.size()) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    {
        // The service stays registered for TonyX: refuse it while the remote is off
        std::lock_guard<std::mutex> g(lock);
        if (!running || c == ph_conn) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
        if (conn == BLE_HS_CONN_HANDLE_NONE) conn = c;
    }
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > 1024) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    std::string text(len, '\0');
    uint16_t got = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, text.data(), len, &got) != 0) return BLE_ATT_ERR_UNLIKELY;
    text.resize(got);
    post_to_ui([c, text] {
        if (!on_command) return;
        std::string reply = on_command(text);
        {
            std::lock_guard<std::mutex> g(lock);
            last_reply = reply;
        }
        notify_reply(c, reply);
    });
    return 0;
}

// Paired phones and computers cache our characteristics. When this list
// changes (GATT_LAYOUT), tell each paired device once ("Service Changed") so
// it reads it again; otherwise it keeps using the old one.
constexpr const char* GATT_LAYOUT = "3";  // 2: data characteristic with write-without-response, 3: TonyX service

void announce_layout(uint16_t c) {
    ble_gap_conn_desc d;
    if (ble_gap_conn_find(c, &d) != 0) return;
    std::string key = "btg" + addr_text(d.peer_id_addr);
    key.erase(std::remove(key.begin(), key.end(), ':'), key.end());  // NVS keys: 15 chars max
    if (hal::kv_get(key.c_str(), "") == GATT_LAYOUT) return;
    ble_svc_gatt_changed(0x0001, 0xFFFF);
    hal::kv_set(key.c_str(), GATT_LAYOUT);
}

int gap_event(ble_gap_event* e, void*) {
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status != 0) {
            advertise();
        } else {
            {
                // The role (remote or Mac) comes with the first characteristic it uses
                std::lock_guard<std::mutex> g(lock);
                peripherals.push_back(e->connect.conn_handle);
            }
            // Faster link for file transfer: 15-30 ms interval (what iPhones accept),
            // 2M radio and long packets when the other side supports them
            ble_gap_upd_params up = {};
            up.itvl_min = 12;  // x 1.25 ms
            up.itvl_max = 24;
            up.supervision_timeout = 400;  // x 10 ms
            ble_gap_update_params(e->connect.conn_handle, &up);
            ble_gap_set_prefered_le_phy(e->connect.conn_handle, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
            ble_gap_set_data_len(e->connect.conn_handle, 251, 2120);
            esp32::mem_note("bt peer connect");
        }
        ESP_LOGI(TAG, "connect %d", e->connect.status);
        advertise();  // room for the other role
        break;
    case BLE_GAP_EVENT_DISCONNECT: {
        uint16_t h = e->disconnect.conn.conn_handle;
        bool was_mac = false;
        {
            std::lock_guard<std::mutex> g(lock);
            peripherals.erase(std::remove(peripherals.begin(), peripherals.end(), h), peripherals.end());
            if (conn == h) conn = BLE_HS_CONN_HANDLE_NONE;
            if (ph_conn == h) {
                ph_conn = BLE_HS_CONN_HANDLE_NONE;
                was_mac = true;
            }
        }
        post_to_ui([was_mac] {
            if (on_passkey) on_passkey(0);
            if (ph_passkey) ph_passkey(0);
            if (was_mac && ph_state) ph_state(false);
        });
        advertise();
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE: {
        uint16_t h = e->subscribe.conn_handle, a = e->subscribe.attr_handle;
        bool mac = a == ph_command_handle || a == ph_status_handle;
        // Subscriptions restored from a bond say nothing about what the device
        // does now: only real ones (and not unsubscribes) give a role
        bool real = e->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE && e->subscribe.cur_notify + e->subscribe.cur_indicate > 0;
        if (!real) break;
        bool claimed = false;
        {
            std::lock_guard<std::mutex> g(lock);
            if (mac && ph_conn == BLE_HS_CONN_HANDLE_NONE && ph_running) {
                ph_conn = h;
                if (conn == h) conn = BLE_HS_CONN_HANDLE_NONE;
                claimed = true;
            } else if (a == command_handle && conn == BLE_HS_CONN_HANDLE_NONE && ph_conn != h) {
                conn = h;
            }
        }
        if (claimed) {
            ESP_LOGW(TAG, "tonyx: Mac subscribed on link %d", h);
            post_to_ui([] { if (ph_state) ph_state(true); });
        }
        break;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (e->passkey.params.action == BLE_SM_IOACT_DISP) {
            ble_sm_io io = {};
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = hal::random32() % 1000000;
            ble_sm_inject_io(e->passkey.conn_handle, &io);
            uint32_t key = io.passkey;
            post_to_ui([key] {
                // One code screen: the remote's while it's on, else TonyX's
                bool remote;
                {
                    std::lock_guard<std::mutex> g(lock);
                    remote = running;
                }
                if (remote && on_passkey) on_passkey(key);
                else if (ph_passkey) ph_passkey(key);
            });
        }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "encryption %d", e->enc_change.status);
        if (e->enc_change.status == 0) announce_layout(e->enc_change.conn_handle);
        post_to_ui([] {
            if (on_passkey) on_passkey(0);
            if (ph_passkey) ph_passkey(0);
        });
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The phone forgot us but we still have its old keys: drop them, pair again
        ble_gap_conn_desc d;
        if (ble_gap_conn_find(e->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
        break;
    }
    return 0;
}

// ---- TonyX service ----

// Claims the link for the Mac on its first write; a second Mac is refused
bool ph_claim(uint16_t c) {
    bool claimed = false;
    {
        std::lock_guard<std::mutex> g(lock);
        if (!ph_running) {
            ESP_LOGW(TAG, "tonyx: write from %d refused, TonyX is off", c);
            return false;
        }
        if (ph_conn == BLE_HS_CONN_HANDLE_NONE) {
            ph_conn = c;
            claimed = true;
            // Only the Mac uses this service. A bond restored as "remote" (a
            // Mac that once opened the remote page) doesn't make it the remote.
            if (conn == c) conn = BLE_HS_CONN_HANDLE_NONE;
        }
        if (ph_conn != c) {
            ESP_LOGW(TAG, "tonyx: write from %d refused, another Mac (%d) is connected", c, ph_conn);
            return false;
        }
    }
    if (claimed) {
        ESP_LOGW(TAG, "tonyx: Mac on link %d", c);
        post_to_ui([] { if (ph_state) ph_state(true); });
    }
    return true;
}

int on_ph_access(uint16_t c, uint16_t attr, ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        if (attr != ph_status_handle) return BLE_ATT_ERR_READ_NOT_PERMITTED;
        std::lock_guard<std::mutex> g(lock);
        return os_mbuf_append(ctxt->om, ph_status_value.data(), ph_status_value.size()) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    if (attr != ph_telemetry_handle && attr != ph_response_handle) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    if (!ph_claim(c)) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > 512) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    std::string frag(len, '\0');
    uint16_t got = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, frag.data(), len, &got) != 0) return BLE_ATT_ERR_UNLIKELY;
    frag.resize(got);
    hal::PhChannel ch = attr == ph_telemetry_handle ? hal::PhChannel::Telemetry : hal::PhChannel::Response;
    post_to_ui([ch, frag = std::move(frag)] { if (ph_rx) ph_rx(ch, frag); });
    return 0;
}

void define_tonyx_service() {
    for (int i = 0; i < 5; i++) {
        ph_uuid[i].u.type = BLE_UUID_TYPE_128;
        memcpy(ph_uuid[i].value, PH_UUID_BASE, 16);
        ph_uuid[i].value[12] = (uint8_t)(i + 1);  // 7a6f01(01..05)
    }
    constexpr ble_gatt_chr_flags SECURE_WRITE = BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN;
    ph_chrs[0] = {};
    ph_chrs[0].uuid = &ph_uuid[1].u;  // telemetry: Mac -> TonyOS, no response (fast)
    ph_chrs[0].access_cb = on_ph_access;
    ph_chrs[0].flags = BLE_GATT_CHR_F_WRITE_NO_RSP | SECURE_WRITE;
    ph_chrs[0].val_handle = &ph_telemetry_handle;
    ph_chrs[1] = {};
    ph_chrs[1].uuid = &ph_uuid[2].u;  // command: TonyOS -> Mac
    ph_chrs[1].access_cb = on_ph_access;
    ph_chrs[1].flags = BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN;
    ph_chrs[1].val_handle = &ph_command_handle;
    ph_chrs[2] = {};
    ph_chrs[2].uuid = &ph_uuid[3].u;  // response: Mac -> TonyOS, acknowledged
    ph_chrs[2].access_cb = on_ph_access;
    ph_chrs[2].flags = BLE_GATT_CHR_F_WRITE | SECURE_WRITE;
    ph_chrs[2].val_handle = &ph_response_handle;
    ph_chrs[3] = {};
    ph_chrs[3].uuid = &ph_uuid[4].u;  // status
    ph_chrs[3].access_cb = on_ph_access;
    ph_chrs[3].flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN | BLE_GATT_CHR_F_NOTIFY;
    ph_chrs[3].val_handle = &ph_status_handle;
    ph_chrs[4] = {};  // end of list
    svcs[1] = {};
    svcs[1].type = BLE_GATT_SVC_TYPE_PRIMARY;
    svcs[1].uuid = &ph_uuid[0].u;
    svcs[1].characteristics = ph_chrs;
    svcs[2] = {};
}

void run_when_synced();

void on_sync() {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &own_addr_type);
    {
        std::lock_guard<std::mutex> g(lock);
        synced = true;
    }
    advertise();
    run_when_synced();
}

void host_task(void*) {
    nimble_port_run();  // returns only after nimble_port_stop()
    nimble_port_freertos_deinit();
}

void define_service() {
    service_uuid.u.type = BLE_UUID_TYPE_128;
    memcpy(service_uuid.value, SERVICE_UUID, 16);
    command_uuid.u.type = BLE_UUID_TYPE_128;
    memcpy(command_uuid.value, COMMAND_UUID, 16);
    data_uuid.u.type = BLE_UUID_TYPE_128;
    memcpy(data_uuid.value, DATA_UUID, 16);
    chrs[0] = {};
    chrs[0].uuid = &command_uuid.u;
    chrs[0].access_cb = on_access;
    chrs[0].flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC |
                    BLE_GATT_CHR_F_WRITE_AUTHEN | BLE_GATT_CHR_F_NOTIFY;
    chrs[0].val_handle = &command_handle;
    chrs[1] = {};
    chrs[1].uuid = &data_uuid.u;
    chrs[1].access_cb = on_data_access;
    chrs[1].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN | BLE_GATT_CHR_F_NOTIFY;
    chrs[1].val_handle = &data_handle;
    chrs[2] = {};  // end of list
    svcs[0] = {};
    svcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    svcs[0].uuid = &service_uuid.u;
    svcs[0].characteristics = chrs;
    define_tonyx_service();  // svcs[1], end of list in svcs[2]
}

} // namespace

namespace {

// Starts the NimBLE host once (remote, TonyX or a scan, whichever comes first).
// The remote's service is always registered; it only advertises while on.
void start_host() {
    if (inited) return;
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed");
        return;
    }
    inited = true;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = [](int reason) { ESP_LOGW(TAG, "reset %d", reason); };
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;  // we show the passkey, the phone types it
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    define_service();
    if (ble_gatts_count_cfg(svcs) != 0 || ble_gatts_add_svcs(svcs) != 0) ESP_LOGE(TAG, "GATT setup failed");
    ble_svc_gap_device_name_set(gap_name().c_str());
    ble_att_set_preferred_mtu(512);
    ble_store_config_init();
    nimble_port_freertos_init(host_task);  // host task (core 0, see sdkconfig)
}

} // namespace

void hal::bt_start(const char* name, std::function<std::string(const std::string&)> command,
                   std::function<void(uint32_t)> passkey) {
    on_command = std::move(command);
    on_passkey = std::move(passkey);
    {
        std::lock_guard<std::mutex> g(lock);
        running = true;
        device_name = name;
    }
    if (inited) {
        ble_svc_gap_device_name_set(gap_name().c_str());
        ble_gap_adv_stop();  // new fields
        return advertise();
    }
    start_host();
}

void hal::bt_stop() {
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        running = false;
        c = conn;
    }
    if (!inited) return;
    ble_gap_adv_stop();
    if (c != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    ble_svc_gap_device_name_set(gap_name().c_str());
    advertise();  // still for TonyX when it's on
}

std::vector<hal::BtDevice> hal::bt_paired() {
    std::vector<BtDevice> out;
    if (!inited) return out;
    ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return out;
    ble_addr_t now = {};
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        c = conn;
    }
    ble_gap_conn_desc d;
    bool have = c != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(c, &d) == 0;
    if (have) now = d.peer_id_addr;
    uint16_t mc;
    {
        std::lock_guard<std::mutex> g(lock);
        mc = ph_conn;
    }
    ble_addr_t mac = {};
    bool have_mac = mc != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(mc, &d) == 0;
    if (have_mac) mac = d.peer_id_addr;
    for (int i = 0; i < n; i++) {
        std::string a = addr_text(peers[i]);
        bool is_mac = have_mac && ble_addr_cmp(&mac, &peers[i]) == 0;
        // BLE bonds don't keep a name: show the end of the address
        out.push_back({(is_mac ? "Mac " : "Phone ") + a.substr(12), a,
                       is_mac || (have && ble_addr_cmp(&now, &peers[i]) == 0)});
    }
    return out;
}

void hal::bt_forget(const std::string& address) {
    if (!inited) return;
    ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return;
    for (int i = 0; i < n; i++) {
        if (addr_text(peers[i]) != address) continue;
        uint16_t c;
        {
            std::lock_guard<std::mutex> g(lock);
            c = conn;
        }
        ble_gap_conn_desc d;
        if (c != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(c, &d) == 0 && ble_addr_cmp(&d.peer_id_addr, &peers[i]) == 0)
            ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
        {
            std::lock_guard<std::mutex> g(lock);
            c = ph_conn;
        }
        if (c != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(c, &d) == 0 && ble_addr_cmp(&d.peer_id_addr, &peers[i]) == 0)
            ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
        ble_store_util_delete_peer(&peers[i]);
    }
}

void hal::bt_on_data(std::function<void(const std::string&)> fn) { on_data = std::move(fn); }

bool hal::bt_connected() { return current_conn() != BLE_HS_CONN_HANDLE_NONE; }

void hal::bt_notify(const std::string& text) {
    if (bt_connected()) notify_reply(0, text);
}

void hal::bt_send(std::string data, std::function<void(int)> progress, std::function<void(bool)> done) {
    if (!bt_connected() || sending.exchange(true)) {
        done(false);
        return;
    }
    auto* job = new SendJob{std::move(data), std::move(progress), std::move(done)};
    if (xTaskCreatePinnedToCoreWithCaps(send_task, "bt_send", 4096, job, 4, nullptr, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        sending = false;
        auto fn = std::move(job->done);
        delete job;
        fn(false);
    }
}

// ---------- TonyX ----------

void hal::ph_start(const char* name, std::function<void(PhChannel, const std::string&)> rx,
                   std::function<void(bool)> state, std::function<void(uint32_t)> passkey) {
    ph_rx = std::move(rx);
    ph_state = std::move(state);
    ph_passkey = std::move(passkey);
    {
        std::lock_guard<std::mutex> g(lock);
        ph_running = true;
        ph_name = name;
    }
    if (inited) {
        ble_svc_gap_device_name_set(gap_name().c_str());
        ble_gap_adv_stop();
        return advertise();
    }
    start_host();
}

void hal::ph_stop() {
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        ph_running = false;
        c = ph_conn;
    }
    if (!inited) return;
    ble_gap_adv_stop();
    if (c != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    ble_svc_gap_device_name_set(gap_name().c_str());
    advertise();  // the remote alone, as before
}

void hal::ph_disconnect() {
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        c = ph_conn;
    }
    if (inited && c != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
}

std::string hal::ph_peer() {
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        c = ph_conn;
    }
    ble_gap_conn_desc d;
    if (!inited || c == BLE_HS_CONN_HANDLE_NONE || ble_gap_conn_find(c, &d) != 0) return "";
    // Only a bonded, authenticated link has a trustworthy identity
    if (!d.sec_state.encrypted || !d.sec_state.authenticated || !d.sec_state.bonded) return "";
    return addr_text(d.peer_id_addr);
}

bool hal::ph_connected() {
    std::lock_guard<std::mutex> g(lock);
    return ph_conn != BLE_HS_CONN_HANDLE_NONE;
}

size_t hal::ph_max_fragment() {
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        c = ph_conn;
    }
    return c == BLE_HS_CONN_HANDLE_NONE ? 20 : chunk_size(c);
}

// One notification, no waiting: the core retries what didn't go out
bool hal::ph_notify(const std::string& fragment) {
    uint16_t c;
    {
        std::lock_guard<std::mutex> g(lock);
        c = ph_conn;
    }
    if (c == BLE_HS_CONN_HANDLE_NONE || fragment.size() > chunk_size(c)) return false;
    os_mbuf* om = ble_hs_mbuf_from_flat(fragment.data(), fragment.size());
    return om && ble_gatts_notify_custom(c, ph_command_handle, om) == 0;  // the mbuf is freed either way
}

void hal::ph_set_status(const std::string& bytes) {
    {
        std::lock_guard<std::mutex> g(lock);
        ph_status_value = bytes;
    }
    if (inited) ble_gatts_chr_updated(ph_status_handle);  // notifies a subscribed Mac
}

// ---------- Scan ----------

namespace {

std::vector<std::function<void()>> after_sync;  // under `lock`

void run_when_synced() {
    std::vector<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> g(lock);
        todo.swap(after_sync);
    }
    for (auto& fn : todo) fn();
}

// Runs `fn` on the host once it's ready (NimBLE needs ~100 ms after start)
void when_synced(std::function<void()> fn) {
    start_host();
    {
        std::lock_guard<std::mutex> g(lock);
        if (!synced) {
            after_sync.push_back(std::move(fn));
            return;
        }
    }
    fn();
}

std::string uuid_text(const ble_uuid_t* u) {
    char buf[BLE_UUID_STR_LEN];
    return ble_uuid_to_str(u, buf);  // "0xfff1" or "e7810a71-73ae-..."
}

std::map<std::string, hal::BleFound> found;  // under `lock`
std::function<void(std::vector<hal::BleFound>)> scan_done;  // UI thread

void finish_scan() {
    std::vector<hal::BleFound> out;
    {
        std::lock_guard<std::mutex> g(lock);
        for (const auto& [key, f] : found)
            if (!f.name.empty() || !f.services.empty()) out.push_back(f);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.rssi > b.rssi; });
    post_to_ui([out] {
        auto fn = std::move(scan_done);
        scan_done = nullptr;
        if (fn) fn(out);
    });
}

int scan_event(ble_gap_event* e, void*) {
    if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        finish_scan();
        return 0;
    }
    if (e->type != BLE_GAP_EVENT_DISC) return 0;
    ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, e->disc.data, e->disc.length_data) != 0) return 0;
    std::string key = addr_text(e->disc.addr);
    std::lock_guard<std::mutex> g(lock);
    hal::BleFound& d = found[key];
    d.address = key;
    d.rssi = e->disc.rssi;
    if (f.name && f.name_len) d.name.assign((const char*)f.name, f.name_len);
    auto add = [&d](const ble_uuid_t* u) {
        std::string t = uuid_text(u);
        if (std::find(d.services.begin(), d.services.end(), t) == d.services.end())
            d.services.push_back(t);
    };
    for (int i = 0; i < f.num_uuids16; i++) add(&f.uuids16[i].u);
    for (int i = 0; i < f.num_uuids128; i++) add(&f.uuids128[i].u);
    return 0;
}

} // namespace

void hal::ble_scan(std::function<void(std::vector<BleFound>)> done) {
    esp32::mem_note("ble scan");
    scan_done = std::move(done);
    when_synced([] {
        {
            std::lock_guard<std::mutex> g(lock);
            found.clear();
        }
        ble_gap_disc_params p = {};
        p.passive = 0;            // scan responses carry the name on most devices
        p.filter_duplicates = 0;  // the controller's filter would drop those responses
        p.itvl = 0x50;            // 50 ms every 80 ms: leaves air time for Wi-Fi
        p.window = 0x30;
        int rc = ble_gap_disc(own_addr_type, 5000, &p, scan_event, nullptr);
        if (rc != 0) {
            ESP_LOGW(TAG, "scan failed %d", rc);
            finish_scan();
        }
    });
}
