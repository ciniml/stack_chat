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

namespace stack_chat {

namespace {

constexpr const char* TAG = "BLE_ADV";
constexpr uint8_t kInstCurrent = 0;  // newest RandomChat frame
constexpr uint8_t kInstPrevious = 1; // one-back RandomChat history; lets receivers recover a missed burst
constexpr uint8_t kInstHello = 2;    // dedicated continuous Hello beacon

BleAdvConfig g_cfg{};
PeerTable g_peer_table;
SemaphoreHandle_t g_peer_mutex = nullptr;
// tx_task wakes on this whenever there are pending API-triggered actions.
// The actual actions to perform are in g_pending_actions (bitmap), so multiple
// rapid send_* calls collapse safely onto a single binary semaphore.
SemaphoreHandle_t g_action_signal = nullptr;
constexpr uint32_t kActionHelloRotate = 1u << 0;
constexpr uint32_t kActionRandomChat = 1u << 1;
std::atomic<uint32_t> g_pending_actions = 0;
std::atomic<uint32_t> g_seq = 0;
std::atomic<bool> g_adv_started = false;
bool g_prev_instance_running = false;
uint8_t g_own_addr_type = BLE_OWN_ADDR_RANDOM;
TaskHandle_t g_tx_task_handle = nullptr;

// Tunable scheduling parameters. Initialized from Kconfig defaults at startup
// and can be updated at runtime via BleAdv::set_*. Read with relaxed atomics
// since each value is independent and we don't need cross-field ordering.
std::atomic<uint32_t> g_random_min_ms{CONFIG_STACK_CHAT_RANDOM_MIN_MS};
std::atomic<uint32_t> g_random_max_ms{CONFIG_STACK_CHAT_RANDOM_MAX_MS};
std::atomic<uint32_t> g_peer_timeout_ms{CONFIG_STACK_CHAT_PEER_TIMEOUT_MS};

// Rolling history. `g_current_ad` is what kInstCurrent is broadcasting right now.
// `g_previous_ad` is what we used to broadcast — promoted to kInstPrevious so a
// receiver who missed our last burst can pick it up here.
PackedAd g_current_ad{};
PackedAd g_previous_ad{};
bool g_has_previous = false;

// Hello beacon: a fresh frame is packed at boot (and on each send_hello())
// and left on kInstHello. The seq field on the wire is always 0 — receivers
// dedup Hello by the FNV-1a hash of the text payload, not by seq.
PackedAd g_hello_ad{};
uint8_t g_last_hello_idx = 0xFF;

// Pack `bytes[0..len]` into a fresh mbuf chain (NimBLE takes ownership on success).
struct os_mbuf* make_mbuf(const std::array<uint8_t, kMaxAdLen>& bytes, size_t len) {
    struct os_mbuf* m = os_msys_get_pkthdr(len, 0);
    if (m == nullptr) {
        return nullptr;
    }
    if (os_mbuf_append(m, bytes.data(), len) != 0) {
        os_mbuf_free_chain(m);
        return nullptr;
    }
    return m;
}

// Load `ad` as the advertising data for `instance`. Caller already verified the
// instance was previously configured via ble_gap_ext_adv_configure().
std_compat::expected<void, esp_err_t> set_instance_data(uint8_t instance, const PackedAd& ad) {
    struct os_mbuf* m = make_mbuf(ad.bytes, ad.len);
    if (m == nullptr) {
        return std_compat::unexpected(ESP_ERR_NO_MEM);
    }
    if (int rc = ble_gap_ext_adv_set_data(instance, m); rc != 0) {
        ESP_LOGW(TAG, "ext_adv_set_data inst=%u rc=%d", instance, rc);
        return std_compat::unexpected(ESP_FAIL);
    }
    return {};
}

// On success, returns the seq# we just used. The seq# advances on every
// push_adv_data() call, regardless of MsgType.
std_compat::expected<uint32_t, esp_err_t> push_adv_data(MsgType type, std::span<const uint8_t> text = {}) {
    const uint32_t seq = g_seq.fetch_add(1, std::memory_order_relaxed) + 1;

    // Rotate history: current → previous, new → current.
    if (g_current_ad.len > 0) {
        g_previous_ad = g_current_ad;
        g_has_previous = true;
    }
    g_current_ad = pack_ad(type, seq, g_cfg.node_uuid, text);

    if (auto r = set_instance_data(kInstCurrent, g_current_ad); !r) {
        return std_compat::unexpected(r.error());
    }

    if (g_has_previous) {
        if (auto r = set_instance_data(kInstPrevious, g_previous_ad); !r) {
            return std_compat::unexpected(r.error());
        }
        // Lazily start instance 1 once we actually have something to put on it.
        if (!g_prev_instance_running) {
            if (int rc = ble_gap_ext_adv_start(kInstPrevious, /*duration=*/0, /*max_events=*/0); rc != 0) {
                ESP_LOGE(TAG, "ext_adv_start inst=1 rc=%d", rc);
            } else {
                g_prev_instance_running = true;
                ESP_LOGI(TAG, "instance 1 (previous) started");
            }
        }
    }
    return seq;
}

std::string_view pick_random_message() {
    return kMessages[esp_random() % kMessageCount];
}

// Pick a Hello message that differs from the previous pick so the receiver's
// hash-based dedup actually fires after each rotation.
std::string_view pick_next_hello_message() {
    uint8_t idx;
    if (kMessageCount <= 1) {
        idx = 0;
    } else {
        do {
            idx = static_cast<uint8_t>(esp_random() % kMessageCount);
        } while (idx == g_last_hello_idx);
    }
    g_last_hello_idx = idx;
    return kMessages[idx];
}

// Pack and load a fresh Hello frame on kInstHello. seq is fixed at 0 because
// Hello is dedup'd by text hash, not by sequence number.
std_compat::expected<void, esp_err_t> push_hello_data(std::string_view text) {
    std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    g_hello_ad = pack_ad(MsgType::Hello, /*seq=*/0, g_cfg.node_uuid, bytes);
    return set_instance_data(kInstHello, g_hello_ad);
}

// Random delay in microseconds, uniformly in [min_ms, max_ms].
int64_t random_chat_delay_us() {
    const uint32_t lo = g_random_min_ms.load(std::memory_order_relaxed);
    const uint32_t hi = g_random_max_ms.load(std::memory_order_relaxed);
    const uint32_t span = (hi >= lo) ? (hi - lo) : 0;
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
        if (f.type == MsgType::Hello) {
            const uint32_t hash = fnv1a32(f.text);
            result = g_peer_table.observe_hello(f.uuid, hash, d.rssi);
            snapshot.hello_hash = hash;
            snapshot.has_hello = true;
        } else {
            result = g_peer_table.observe(f.uuid, f.seq, d.rssi);
            snapshot.last_seq = f.seq;
        }
        snapshot.uuid = f.uuid;
        snapshot.last_seen_us = esp_timer_get_time();
        snapshot.last_rssi_dbm = d.rssi;
        snapshot.in_use = true;
        xSemaphoreGive(g_peer_mutex);
    } else {
        return 0;
    }

    if (g_cfg.on_peer_event) {
        g_cfg.on_peer_event(snapshot, f.type, f.text, result);
    }
    return 0;
}

void start_ext_scan() {
    struct ble_gap_ext_disc_params coded {};
    coded.itvl = 160;  // 100 ms
    coded.window = 80; // 50 ms
    // Passive scan. The transmitter side broadcasts both current and previous
    // frames as independent advertising sets (instances 0 and 1), so we don't
    // need SCAN_REQ to recover history.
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

// Configure one extended-advertising instance with our standard non-connectable
// non-scannable params on Coded PHY. Each instance gets its own non-resolvable
// random address. The SID parameter distinguishes the sets on the wire.
int configure_instance(uint8_t instance, uint8_t sid) {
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
    params.sid = sid;
    params.own_addr_type = BLE_OWN_ADDR_RANDOM;

    // 200 ms advertising interval (0.625 ms units).
    params.itvl_min = 320;
    params.itvl_max = 320;

    // S=2 vs S=8 selection requires the BLE 5.2 "Advertising Coding Selection"
    // feature (HCI LE Set Ext Adv Params V2), which the ESP32-S3 controller in
    // IDF 6.0 does not implement. Leave phy_opt at 0; controller picks default
    // coding (typically S=8 for maximum range).

    if (int rc = ble_gap_ext_adv_configure(instance, &params, /*selected_tx_power=*/nullptr, gap_event_cb, nullptr);
        rc != 0) {
        ESP_LOGE(TAG, "ext_adv_configure inst=%u rc=%d", instance, rc);
        return rc;
    }

    ble_addr_t addr;
    if (int rc = ble_hs_id_gen_rnd(/*nrpa=*/1, &addr); rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_gen_rnd inst=%u rc=%d", instance, rc);
        return rc;
    }
    if (int rc = ble_gap_ext_adv_set_addr(instance, &addr); rc != 0) {
        ESP_LOGE(TAG, "ext_adv_set_addr inst=%u rc=%d", instance, rc);
        return rc;
    }
    return 0;
}

void start_ext_adv() {
    // Configure all three instances upfront. Instance 1 (previous) won't
    // actually transmit until the first push_adv_data rotation populates it;
    // instances 0 (current) and 2 (hello) start right away.
    if (configure_instance(kInstCurrent, /*sid=*/0) != 0) {
        return;
    }
    if (configure_instance(kInstPrevious, /*sid=*/1) != 0) {
        return;
    }
    if (configure_instance(kInstHello, /*sid=*/2) != 0) {
        return;
    }

    // Push an initial RandomChat onto instance 0 so anyone in range hears
    // something the moment we boot. tx_task will schedule subsequent randoms
    // at the usual 10..60 s cadence.
    {
        const auto msg = pick_random_message();
        std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
        auto r = push_adv_data(MsgType::RandomChat, bytes);
        if (!r) {
            ESP_LOGE(TAG, "initial adv data failed");
            return;
        }
        ESP_LOGI(TAG, "tx RandomChat seq=%u (boot) len=%u \"%.*s\"", static_cast<unsigned>(*r),
                 static_cast<unsigned>(msg.size()), static_cast<int>(msg.size()), msg.data());
    }

    // Seed and start the Hello beacon. The controller will keep re-broadcasting
    // this frame at the configured adv interval until send_hello() swaps it.
    {
        const auto msg = pick_next_hello_message();
        if (auto r = push_hello_data(msg); !r) {
            ESP_LOGE(TAG, "initial hello data failed");
            return;
        }
        ESP_LOGI(TAG, "tx Hello (boot) len=%u \"%.*s\"", static_cast<unsigned>(msg.size()),
                 static_cast<int>(msg.size()), msg.data());
    }

    if (int rc = ble_gap_ext_adv_start(kInstCurrent, /*duration=*/0, /*max_events=*/0); rc != 0) {
        ESP_LOGE(TAG, "ext_adv_start inst=0 rc=%d", rc);
        return;
    }
    if (int rc = ble_gap_ext_adv_start(kInstHello, /*duration=*/0, /*max_events=*/0); rc != 0) {
        ESP_LOGE(TAG, "ext_adv_start inst=2 (hello) rc=%d", rc);
        return;
    }

    g_adv_started.store(true, std::memory_order_release);
    ESP_LOGI(TAG, "ext_adv started (Coded PHY, instances 0/current + 2/hello)");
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

// Push a single message frame and leave it on instance 0 (the controller keeps
// re-broadcasting the same frame every ~200 ms until something else replaces
// it). Returns the time at which the push completed.
int64_t emit_message(MsgType type, std::string_view text, const char* label) {
    if (g_adv_started.load(std::memory_order_acquire)) {
        std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
        if (auto r = push_adv_data(type, bytes); r) {
            ESP_LOGI(TAG, "tx %s seq=%u len=%u \"%.*s\"", label, static_cast<unsigned>(*r),
                     static_cast<unsigned>(text.size()), static_cast<int>(text.size()), text.data());
        }
    }
    return esp_timer_get_time();
}

// Current peer-timeout duration as a chrono value. Re-read every time so that
// API-driven changes take effect on the next purge.
std::chrono::milliseconds current_peer_timeout() {
    return std::chrono::milliseconds(g_peer_timeout_ms.load(std::memory_order_relaxed));
}

// Purge period is half the timeout, so a stale entry can be missed by at most
// (timeout * 1.5) before being dropped. Re-read along with the timeout.
int64_t current_purge_period_us() {
    return static_cast<int64_t>(g_peer_timeout_ms.load(std::memory_order_relaxed)) * 1000 / 2;
}

void tx_task(void* /*arg*/) {
    int64_t now = esp_timer_get_time();
    int64_t next_random_us = now + random_chat_delay_us();
    int64_t next_purge_us = now + current_purge_period_us();
    ESP_LOGI(TAG, "next random chat in %lld ms", (next_random_us - now) / 1000);

    for (;;) {
        now = esp_timer_get_time();
        const int64_t next_us = std::min(next_random_us, next_purge_us);
        int64_t wait_us = next_us - now;
        if (wait_us < 0) {
            wait_us = 0;
        }
        TickType_t wait_ticks = pdMS_TO_TICKS(wait_us / 1000);
        if (wait_ticks == 0 && wait_us > 0) {
            wait_ticks = 1;
        }

        if (xSemaphoreTake(g_action_signal, wait_ticks) == pdTRUE) {
            const uint32_t actions = g_pending_actions.exchange(0, std::memory_order_acquire);
            if ((actions & kActionHelloRotate) && g_adv_started.load(std::memory_order_acquire)) {
                const auto msg = pick_next_hello_message();
                if (auto r = push_hello_data(msg); r) {
                    ESP_LOGI(TAG, "tx Hello (update) len=%u \"%.*s\"", static_cast<unsigned>(msg.size()),
                             static_cast<int>(msg.size()), msg.data());
                }
            }
            if (actions & kActionRandomChat) {
                now = emit_message(MsgType::RandomChat, pick_random_message(), "RandomChat (forced)");
                // Reschedule so the regular timer doesn't fire right on top of this one.
                next_random_us = now + random_chat_delay_us();
            } else {
                now = esp_timer_get_time();
            }
            continue;
        }

        now = esp_timer_get_time();
        if (now >= next_random_us) {
            now = emit_message(MsgType::RandomChat, pick_random_message(), "RandomChat");
            next_random_us = now + random_chat_delay_us();
        }

        if (now >= next_purge_us) {
            // Buffer is sized to the whole peer table so a full sweep can be
            // reported atomically without dynamic allocation. ~1.5 KB on the
            // stack at the default table size of 32.
            std::array<PeerInfo, CONFIG_STACK_CHAT_PEER_TABLE_SIZE> lost{};
            size_t lost_count = 0;
            if (xSemaphoreTake(g_peer_mutex, portMAX_DELAY) == pdTRUE) {
                lost_count = g_peer_table.purge_stale(current_peer_timeout(), lost);
                xSemaphoreGive(g_peer_mutex);
            }
            if (lost_count > 0 && g_cfg.on_peer_lost) {
                for (size_t i = 0; i < lost_count; ++i) {
                    (*g_cfg.on_peer_lost)(lost[i]);
                }
            }
            next_purge_us = esp_timer_get_time() + current_purge_period_us();
        }
    }
}

} // namespace

std_compat::expected<std::reference_wrapper<BleAdv>, esp_err_t> BleAdv::init(BleAdvConfig cfg) {
    g_cfg = std::move(cfg);

    g_peer_mutex = xSemaphoreCreateMutex();
    g_action_signal = xSemaphoreCreateBinary();
    if (g_peer_mutex == nullptr || g_action_signal == nullptr) {
        return std_compat::unexpected(ESP_ERR_NO_MEM);
    }

    if (auto err = nimble_port_init(); err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: %d", err);
        return std_compat::unexpected(err);
    }

    ble_hs_cfg.sync_cb = on_host_sync;
    ble_hs_cfg.reset_cb = on_host_reset;

    nimble_port_freertos_init(nimble_host_task);

    if (xTaskCreate(tx_task, "atom_adv_tx", 4096, nullptr, 4, &g_tx_task_handle) != pdPASS) {
        return std_compat::unexpected(ESP_ERR_NO_MEM);
    }

    static BleAdv s_inst;
    return std::ref(s_inst);
}

std_compat::expected<void, esp_err_t> BleAdv::send_hello() {
    if (g_action_signal == nullptr) {
        return std_compat::unexpected(ESP_ERR_INVALID_STATE);
    }
    g_pending_actions.fetch_or(kActionHelloRotate, std::memory_order_release);
    xSemaphoreGive(g_action_signal);
    return {};
}

std_compat::expected<void, esp_err_t> BleAdv::send_random_chat() {
    if (g_action_signal == nullptr) {
        return std_compat::unexpected(ESP_ERR_INVALID_STATE);
    }
    g_pending_actions.fetch_or(kActionRandomChat, std::memory_order_release);
    xSemaphoreGive(g_action_signal);
    return {};
}

namespace {
// Validation range matches the Kconfig `range` clauses so runtime overrides
// behave the same as menuconfig values.
constexpr uint32_t kMinValidMs = 1;
constexpr uint32_t kMaxValidMs = 600000;

uint32_t clamp_ms(int64_t v, uint32_t lo = kMinValidMs) {
    if (v < static_cast<int64_t>(lo)) {
        return lo;
    }
    if (v > static_cast<int64_t>(kMaxValidMs)) {
        return kMaxValidMs;
    }
    return static_cast<uint32_t>(v);
}
} // namespace

void BleAdv::set_random_chat_range(std::chrono::milliseconds min, std::chrono::milliseconds max) {
    uint32_t lo = clamp_ms(min.count());
    uint32_t hi = clamp_ms(max.count());
    if (lo > hi) {
        std::swap(lo, hi);
    }
    g_random_min_ms.store(lo, std::memory_order_relaxed);
    g_random_max_ms.store(hi, std::memory_order_relaxed);
    ESP_LOGI(TAG, "random chat range set to %u..%u ms", static_cast<unsigned>(lo), static_cast<unsigned>(hi));
}

std::pair<std::chrono::milliseconds, std::chrono::milliseconds> BleAdv::random_chat_range() const {
    return {std::chrono::milliseconds(g_random_min_ms.load(std::memory_order_relaxed)),
            std::chrono::milliseconds(g_random_max_ms.load(std::memory_order_relaxed))};
}

void BleAdv::set_peer_timeout(std::chrono::milliseconds timeout) {
    const uint32_t v = clamp_ms(timeout.count(), /*lo=*/1000);
    g_peer_timeout_ms.store(v, std::memory_order_relaxed);
    ESP_LOGI(TAG, "peer timeout set to %u ms", static_cast<unsigned>(v));
}

std::chrono::milliseconds BleAdv::peer_timeout() const {
    return std::chrono::milliseconds(g_peer_timeout_ms.load(std::memory_order_relaxed));
}

} // namespace stack_chat
