#include "ble_adv.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/ble.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"

#include "sdkconfig.h"

namespace atom::adv {

namespace {

constexpr const char* TAG = "BLE_ADV";
constexpr uint8_t kAdvInstance = 0;

BleAdvConfig g_cfg{};
PeerTable g_peer_table;
SemaphoreHandle_t g_peer_mutex = nullptr;
SemaphoreHandle_t g_button_signal = nullptr;
std::atomic<uint32_t> g_seq = 0;
std::atomic<bool> g_adv_started = false;
uint8_t g_own_addr_type = BLE_OWN_ADDR_RANDOM;
TaskHandle_t g_tx_task_handle = nullptr;

Frame build_frame(MsgType type, uint8_t flags) {
    Frame f{
        .company_id = kCompanyId,
        .magic = kMagic,
        .version = kVersion,
        .uuid = g_cfg.node_uuid,
        .seq = g_seq.fetch_add(1, std::memory_order_relaxed) + 1,
        .type = type,
        .flags = flags,
    };
    return f;
}

std::expected<void, esp_err_t> push_adv_data(MsgType type, uint8_t flags = 0) {
    auto ad = pack_ad(build_frame(type, flags));
    struct os_mbuf* m = os_msys_get_pkthdr(ad.size(), 0);
    if (m == nullptr) {
        ESP_LOGE(TAG, "os_msys_get_pkthdr failed");
        return std::unexpected(ESP_ERR_NO_MEM);
    }
    if (os_mbuf_append(m, ad.data(), ad.size()) != 0) {
        os_mbuf_free_chain(m);
        return std::unexpected(ESP_ERR_NO_MEM);
    }
    int rc = ble_gap_ext_adv_set_data(kAdvInstance, m);
    if (rc != 0) {
        ESP_LOGW(TAG, "ext_adv_set_data rc=%d", rc);
        return std::unexpected(ESP_FAIL);
    }
    return {};
}

uint8_t pick_random_msg_id() {
    return static_cast<uint8_t>(esp_random() % kMessageCount);
}

// Random delay in microseconds, uniformly in [min_ms, max_ms].
int64_t random_chat_delay_us() {
    constexpr uint32_t lo = CONFIG_ATOM_RANDOM_CHAT_MIN_MS;
    constexpr uint32_t hi = CONFIG_ATOM_RANDOM_CHAT_MAX_MS;
    constexpr uint32_t span = (hi >= lo) ? (hi - lo) : 0;
    const uint32_t delay_ms = lo + (span == 0 ? 0 : (esp_random() % (span + 1)));
    return static_cast<int64_t>(delay_ms) * 1000;
}

// Walks AD entries looking for Manufacturer-Specific Data (0xFF) with our CID.
std::optional<Frame> find_frame_in_ad(std::span<const uint8_t> ad) {
    size_t i = 0;
    while (i + 1 < ad.size()) {
        const uint8_t len = ad[i];
        if (len == 0) {
            break;
        }
        if (i + 1 + len > ad.size()) {
            break;
        }
        const uint8_t type = ad[i + 1];
        if (type == kAdTypeMfr) {
            // Body starts after [len][type], length = len - 1
            std::span<const uint8_t> body(ad.data() + i + 2, len - 1);
            if (auto f = parse_mfr_body(body); f) {
                return f;
            }
        }
        i += 1 + len;
    }
    return std::nullopt;
}

int gap_event_cb(struct ble_gap_event* event, void* /*arg*/) {
    if (event->type != BLE_GAP_EVENT_EXT_DISC) {
        return 0;
    }
    const auto& d = event->ext_disc;
    std::span<const uint8_t> ad(d.data, d.length_data);
    auto frame_opt = find_frame_in_ad(ad);
    if (!frame_opt) {
        return 0;
    }
    const Frame& f = *frame_opt;

    // Ignore our own frames (loopback could happen if controller echoes).
    if (f.uuid == g_cfg.node_uuid) {
        return 0;
    }

    PeerTable::ObserveResult result;
    PeerInfo snapshot{};
    if (xSemaphoreTake(g_peer_mutex, portMAX_DELAY) == pdTRUE) {
        result = g_peer_table.observe(f.uuid, f.seq, d.rssi);
        // Build a PeerInfo snapshot for the callback.
        snapshot.uuid = f.uuid;
        snapshot.last_seq = f.seq;
        snapshot.last_seen_us = esp_timer_get_time();
        snapshot.last_rssi_dbm = d.rssi;
        snapshot.in_use = true;
        xSemaphoreGive(g_peer_mutex);
    } else {
        return 0;
    }

    if (g_cfg.on_peer_event) {
        g_cfg.on_peer_event(snapshot, f.type, f.flags, result);
    }
    return 0;
}

void start_ext_scan() {
    struct ble_gap_ext_disc_params coded {};
    coded.itvl = 160;  // 100 ms
    coded.window = 80; // 50 ms
    coded.passive = 1;

    int rc = ble_gap_ext_disc(g_own_addr_type,
                              /*duration=*/0,
                              /*period=*/0,
                              /*filter_duplicates=*/0,
                              /*filter_policy=*/BLE_HCI_SCAN_FILT_NO_WL,
                              /*limited=*/0,
                              /*uncoded_params=*/nullptr,
                              /*coded_params=*/&coded, gap_event_cb, nullptr);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_ext_disc rc=%d", rc);
    } else {
        ESP_LOGI(TAG, "ext_disc started (Coded PHY only)");
    }
}

void start_ext_adv() {
    struct ble_gap_ext_adv_params params {};
    params.connectable = 0;
    params.scannable = 0;
    params.directed = 0;
    params.high_duty_directed = 0;
    params.legacy_pdu = 0;
    params.anonymous = 0;
    params.include_tx_power = 0;
    params.scan_req_notif = 0;
    params.primary_phy = BLE_HCI_LE_PHY_CODED;
    params.secondary_phy = BLE_HCI_LE_PHY_CODED;
    params.tx_power = 127; // no preference
    params.sid = 0;
    params.own_addr_type = BLE_OWN_ADDR_RANDOM;

    // 200 ms advertising interval (0.625 ms units).
    params.itvl_min = 320;
    params.itvl_max = 320;

    // S=2 vs S=8 selection requires the BLE 5.2 "Advertising Coding Selection"
    // feature (HCI LE Set Ext Adv Params V2), which the ESP32-S3 controller in
    // IDF 6.0 does not implement. Leave phy_opt at 0; controller picks default
    // coding (typically S=8 for maximum range).

    int rc = ble_gap_ext_adv_configure(kAdvInstance, &params, /*selected_tx_power=*/nullptr, gap_event_cb, nullptr);
    if (rc != 0) {
        ESP_LOGE(TAG, "ext_adv_configure rc=%d", rc);
        return;
    }

    // Non-resolvable random address per multi_adv example.
    ble_addr_t addr;
    if (ble_hs_id_gen_rnd(/*nrpa=*/1, &addr) != 0) {
        ESP_LOGE(TAG, "ble_hs_id_gen_rnd failed");
        return;
    }
    if (ble_gap_ext_adv_set_addr(kAdvInstance, &addr) != 0) {
        ESP_LOGE(TAG, "ext_adv_set_addr failed");
        return;
    }

    if (auto r = push_adv_data(MsgType::Heartbeat); !r) {
        ESP_LOGE(TAG, "initial adv data failed");
        return;
    }

    if (ble_gap_ext_adv_start(kAdvInstance, /*duration=*/0, /*max_events=*/0) != 0) {
        ESP_LOGE(TAG, "ext_adv_start failed");
        return;
    }

    g_adv_started.store(true, std::memory_order_release);
    ESP_LOGI(TAG, "ext_adv started (Coded PHY)");
}

void on_host_sync() {
    int rc = ble_hs_util_ensure_addr(/*priv=*/0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ensure_addr rc=%d", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(/*priv=*/0, &g_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "id_infer_auto rc=%d", rc);
        return;
    }
    start_ext_adv();
    start_ext_scan();
}

void on_host_reset(int reason) {
    ESP_LOGW(TAG, "nimble reset reason=%d", reason);
    g_adv_started.store(false, std::memory_order_release);
}

extern "C" void nimble_host_task(void* /*param*/) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// Burst the given message frame, then restore Heartbeat. Returns the time at
// which the burst finished (esp_timer_get_time() reading).
int64_t emit_burst(MsgType type, uint8_t msg_id, const char* label) {
    constexpr TickType_t kBurstTicks = pdMS_TO_TICKS(CONFIG_ATOM_BURST_DURATION_MS);
    if (g_adv_started.load(std::memory_order_acquire)) {
        (void)push_adv_data(type, msg_id);
        const auto txt = message_text(msg_id);
        ESP_LOGI(TAG, "%s burst id=%u \"%.*s\"", label, msg_id, static_cast<int>(txt.size()), txt.data());
    }
    vTaskDelay(kBurstTicks);
    if (g_adv_started.load(std::memory_order_acquire)) {
        (void)push_adv_data(MsgType::Heartbeat);
    }
    return esp_timer_get_time();
}

void tx_task(void* /*arg*/) {
    constexpr int64_t kHeartbeatPeriodUs = static_cast<int64_t>(CONFIG_ATOM_ADV_INTERVAL_MS) * 1000;
    constexpr auto kPeerTimeout = std::chrono::milliseconds(CONFIG_ATOM_PEER_TIMEOUT_MS);
    constexpr int64_t kPurgePeriodUs = kHeartbeatPeriodUs;

    int64_t now = esp_timer_get_time();
    int64_t next_heartbeat_us = now + kHeartbeatPeriodUs;
    int64_t next_random_us = now + random_chat_delay_us();
    int64_t next_purge_us = now + kPurgePeriodUs;
    ESP_LOGI(TAG, "first random chat in %lld ms", (next_random_us - now) / 1000);

    for (;;) {
        now = esp_timer_get_time();
        const int64_t next_us = std::min({next_heartbeat_us, next_random_us, next_purge_us});
        int64_t wait_us = next_us - now;
        if (wait_us < 0) {
            wait_us = 0;
        }
        TickType_t wait_ticks = pdMS_TO_TICKS(wait_us / 1000);
        if (wait_ticks == 0 && wait_us > 0) {
            wait_ticks = 1;
        }

        if (xSemaphoreTake(g_button_signal, wait_ticks) == pdTRUE) {
            const uint8_t msg_id = pick_random_msg_id();
            now = emit_burst(MsgType::ButtonPress, msg_id, "ButtonPress");
            // Reschedule the random chat so we don't pile two bursts on top of each other.
            next_random_us = now + random_chat_delay_us();
            next_heartbeat_us = now + kHeartbeatPeriodUs;
            continue;
        }

        now = esp_timer_get_time();
        if (now >= next_random_us) {
            const uint8_t msg_id = pick_random_msg_id();
            now = emit_burst(MsgType::RandomChat, msg_id, "RandomChat");
            next_random_us = now + random_chat_delay_us();
            next_heartbeat_us = now + kHeartbeatPeriodUs;
        } else if (now >= next_heartbeat_us) {
            if (g_adv_started.load(std::memory_order_acquire)) {
                (void)push_adv_data(MsgType::Heartbeat);
            }
            next_heartbeat_us = esp_timer_get_time() + kHeartbeatPeriodUs;
        }

        if (now >= next_purge_us) {
            if (xSemaphoreTake(g_peer_mutex, portMAX_DELAY) == pdTRUE) {
                g_peer_table.purge_stale(kPeerTimeout);
                xSemaphoreGive(g_peer_mutex);
            }
            next_purge_us = esp_timer_get_time() + kPurgePeriodUs;
        }
    }
}

} // namespace

std::expected<BleAdv*, esp_err_t> BleAdv::init(BleAdvConfig cfg) {
    g_cfg = std::move(cfg);

    g_peer_mutex = xSemaphoreCreateMutex();
    g_button_signal = xSemaphoreCreateBinary();
    if (g_peer_mutex == nullptr || g_button_signal == nullptr) {
        return std::unexpected(ESP_ERR_NO_MEM);
    }

    if (auto err = nimble_port_init(); err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: %d", err);
        return std::unexpected(err);
    }

    ble_hs_cfg.sync_cb = on_host_sync;
    ble_hs_cfg.reset_cb = on_host_reset;

    nimble_port_freertos_init(nimble_host_task);

    if (xTaskCreate(tx_task, "atom_adv_tx", 4096, nullptr, 4, &g_tx_task_handle) != pdPASS) {
        return std::unexpected(ESP_ERR_NO_MEM);
    }

    static BleAdv s_inst;
    return &s_inst;
}

std::expected<void, esp_err_t> BleAdv::send_button_press() {
    if (g_button_signal == nullptr) {
        return std::unexpected(ESP_ERR_INVALID_STATE);
    }
    xSemaphoreGive(g_button_signal);
    return {};
}

} // namespace atom::adv
