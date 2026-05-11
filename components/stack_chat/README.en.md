# `stack_chat` — connection-less BLE encounter gossip

> 日本語版: [README.md](README.md)

A tiny BLE-only "swarm chat" component for ESP-IDF. Every node broadcasts a
short text frame over **BLE 5 Extended Advertising on Coded PHY**, and every
node passively scans for the same kind of frame from peers. There is no
provisioner, no GATT connection, no key exchange — just adverts in the air.

Receivers deduplicate by `(NodeUUID, SeqNum)`. Senders run **two parallel
advertising sets** (current frame + previous frame) so a receiver who misses
one packet can still recover the previous burst from the second set.

The component is host-only — it depends on **NimBLE** and the ESP-IDF
`bt`/`nvs_flash`/`esp_timer` components. It will not coexist with a Bluedroid
build in the same firmware.

---

## Features at a glance

- **Connection-less broadcast**: no pairing, no provisioner — power on and
  you're in the swarm
- **Coded PHY by default** (long range, controller picks S=2 or S=8)
- **Persistent 8-byte NodeUUID** (random on first boot, stored in NVS)
- **Two adv sets** for one-frame redundancy
- **Event types**: `Hello` (a node announces itself to peers; fired by the
  application, e.g. on a user button press) and `RandomChat` (10–60 s random
  timer at boot, runtime-tunable)
- **Per-peer dedup** with sequence-number gap detection
- **Runtime tuning** of timing parameters via C++ setters

---

## Wire format

A single Manufacturer-Specific Data AD entry (AD type `0xFF`):

```
offset  size  field
------  ----  ------------------------------------------
   0     2   Company ID (0x02E5, Espressif, little-endian)
   2     1   Magic     (0xA7)
   3     1   Version   (0x01)
   4     8   NodeUUID
  12     4   SeqNum    (little-endian, monotonic per push)
  16     1   MsgType   (0x02 Hello / 0x03 RandomChat)
  17     1   TextLen   (N, 0..kMaxTextLen)
  18     N   Text      (UTF-8, no terminator)
```

Max payload: 18 + 200 = 218 bytes of frame, fits in the 254-byte Coded PHY
AUX_ADV_IND limit.

---

## Public API (all in `namespace stack_chat`)

### Types — [frame.hpp](frame.hpp)

```cpp
enum class MsgType : uint8_t {
    Hello      = 0x02, // a node announces itself to nearby peers
    RandomChat = 0x03,
};

inline constexpr size_t kNodeUuidLen = 8;
using NodeUuid = std::array<uint8_t, kNodeUuidLen>;

inline constexpr size_t kMaxTextLen = 200;
```

### Persistent node identity — [node_id.hpp](node_id.hpp)

```cpp
class NodeId {
public:
    // Loads the UUID from NVS namespace "stack_chat", key "node_uuid", or
    // generates a fresh 8-byte random one on first call and persists it.
    // On success returns a std::reference_wrapper to the process-wide
    // singleton (std::expected can't hold a bare T& by standard), use .get()
    // to obtain a NodeId&. Valid for the lifetime of the program.
    static std_compat::expected<std::reference_wrapper<NodeId>, esp_err_t> instance();

    std::span<const uint8_t, kNodeUuidLen> uuid() const;

    // Erase the persisted UUID and reboot. Never returns on success.
    std_compat::expected<void, esp_err_t> regenerate_and_restart();
};
```

### Peer dedup table — [peer_table.hpp](peer_table.hpp)

```cpp
struct PeerInfo {
    NodeUuid uuid;
    uint32_t last_seq;
    uint32_t prev_seq;
    bool     has_prev;
    int64_t  last_seen_us;
    int8_t   last_rssi_dbm;
    bool     in_use;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // duplicate of last_seq or prev_seq
        NewPeer,    // first frame from this UUID
        NewMessage, // seq advanced past last_seq
        GapFilled,  // older than last_seq but newer than prev_seq
                    // (recovered from instance-1 advert)
    };
    // ...
};
```

The component owns its own `PeerTable` internally; callers get the relevant
info through the receiver callback.

### Main entry point — [ble_adv.hpp](ble_adv.hpp)

```cpp
using PeerEventCallback = std::function<void(
    const PeerInfo&        peer,
    MsgType                type,
    std::span<const uint8_t> text,   // valid only inside the callback
    PeerTable::ObserveResult result)>;

struct BleAdvConfig {
    NodeUuid           node_uuid;
    PeerEventCallback  on_peer_event;
};

class BleAdv {
public:
    // On success returns a std::reference_wrapper to the process-wide
    // singleton; use .get() to obtain a BleAdv&. Valid for the lifetime of
    // the program.
    static std_compat::expected<std::reference_wrapper<BleAdv>, esp_err_t> init(BleAdvConfig cfg);

    // Trigger one Hello burst (node self-announcement). Safe to call from any task.
    std_compat::expected<void, esp_err_t> send_hello();

    // Runtime tuning. Kconfig values are used as boot defaults.
    void set_random_chat_range(std::chrono::milliseconds min,
                               std::chrono::milliseconds max);
    std::pair<std::chrono::milliseconds, std::chrono::milliseconds>
         random_chat_range() const;

    void                      set_peer_timeout(std::chrono::milliseconds timeout);
    std::chrono::milliseconds peer_timeout() const;
};
```

---

## Basic usage

```cpp
#include <chrono>
#include "esp_log.h"
#include "nvs_flash.h"

#include "ble_adv.hpp"   // stack_chat::BleAdv et al.
#include "frame.hpp"
#include "node_id.hpp"

using namespace std::chrono_literals;

extern "C" void app_main() {
    // 1) NVS must be initialised before NodeId touches it.
    ESP_ERROR_CHECK(nvs_flash_init());

    // 2) Load or generate the persistent 8-byte UUID.
    auto& node = stack_chat::NodeId::instance()->get();  // assume success here
    ESP_LOGI("APP", "uuid=%02x%02x...", node.uuid()[0], node.uuid()[1]);

    // 3) Configure the chat instance.
    stack_chat::BleAdvConfig cfg;
    std::copy(node.uuid().begin(), node.uuid().end(), cfg.node_uuid.begin());
    cfg.on_peer_event = [](const stack_chat::PeerInfo&        peer,
                           stack_chat::MsgType                type,
                           std::span<const uint8_t>           text,
                           stack_chat::PeerTable::ObserveResult result) {
        if (result == stack_chat::PeerTable::ObserveResult::Ignored) return;
        ESP_LOGI("APP", "rx from %02x%02x... seq=%u rssi=%d \"%.*s\"",
                 peer.uuid[0], peer.uuid[1],
                 static_cast<unsigned>(peer.last_seq),
                 peer.last_rssi_dbm,
                 static_cast<int>(text.size()),
                 reinterpret_cast<const char*>(text.data()));
    };

    // 4) Start advertising + scanning. Spawns an internal FreeRTOS task that
    //    schedules RandomChat sends and drives the dedup table purge.
    auto& adv = stack_chat::BleAdv::init(std::move(cfg))->get();

    // 5) Optional: trigger a Hello burst on demand from your button ISR
    //    / app code.
    //    adv.send_hello();

    // 6) Optional: tighten or relax timing at runtime.
    //    adv.set_random_chat_range(2s, 5s);
    //    adv.set_peer_timeout(30s);
}
```

### Lifecycle summary

| Phase | Who | What |
|---|---|---|
| Boot | caller | `nvs_flash_init()` |
| Boot | caller | `NodeId::instance()` — first call may generate + persist |
| Boot | caller | `BleAdv::init(cfg)` — brings up NimBLE, starts adv instance 0 with an initial `RandomChat`, starts the scan |
| Background | component | random timer fires at 10–60 s (default) → push a fresh `RandomChat` frame, rotating the previous one onto adv instance 1 |
| Background | component | `purge_stale` runs every `peer_timeout / 2` to drop silent peers |
| Event | caller | `send_hello()` — switches the next push to `Hello` (self-announcement), picks a random pre-canned text |
| RX | component | every parsed frame goes through `PeerTable::observe` → `on_peer_event` |

### Frame text

The sender currently picks a random pre-canned message from `kMessages` in
[frame.hpp](frame.hpp) for both `Hello` and `RandomChat`. There is no public
API yet to inject a custom text; if you want one, add an overload of
`send_hello()` taking a `std::string_view` and wire it through
`push_adv_data()` in `ble_adv.cpp`.

---

## Configuration

### Kconfig defaults (set in `menuconfig` → `Stack Chat (BLE encounter gossip)`)

| Symbol | Default | Range | Runtime-changeable? |
|---|---|---|---|
| `STACK_CHAT_PEER_TABLE_SIZE` | 32 | 4–256 | No (compile-time `std::array` capacity) |
| `STACK_CHAT_PEER_TIMEOUT_MS` | 90000 | 1000–600000 | Yes (`set_peer_timeout`) |
| `STACK_CHAT_RANDOM_MIN_MS` | 10000 | 1000–600000 | Yes (`set_random_chat_range`) |
| `STACK_CHAT_RANDOM_MAX_MS` | 60000 | 1000–600000 | Yes (`set_random_chat_range`) |

### NVS

| Namespace | Key | Type | Purpose |
|---|---|---|---|
| `stack_chat` | `node_uuid` | blob (8 B) | Persistent NodeUUID |

`NodeId::regenerate_and_restart()` erases the key and reboots.

---

## Component dependencies

```cmake
idf_component_register(
    ...
    REQUIRES  std_compat                       # std::expected shim
    PRIV_REQUIRES bt nvs_flash esp_timer esp_system esp_hw_support)
```

A consumer of `stack_chat` needs `REQUIRES stack_chat std_compat` in its own
`idf_component_register()` call.

---

## Known limitations / gotchas

- **NimBLE only.** Cannot coexist with the Bluedroid host in the same build —
  do not try to combine with a BLE-Mesh project. If you must share a repo with
  a Bluedroid sample, trim `stack_chat` out of that project via
  `set(COMPONENTS main)` in its top-level `CMakeLists.txt`.
- **Coded PHY S=2 vs S=8 is not selectable** on the ESP32-S3 controller in
  ESP-IDF 6.0 (no HCI V2 support). The controller falls back to its default
  (typically S=8, max range).
- **Plaintext on air.** No authentication or encryption — anyone with a BLE 5
  scanner can read and impersonate. Add AES-CCM at the application layer if
  that matters.
- **PEER_TABLE_SIZE is compile-time.** Change it via Kconfig and reflash to
  raise/lower capacity.
- **Random NodeUUID is per-device, not per-flash.** Reflashing without erasing
  NVS keeps the same UUID. Erase NVS or call `regenerate_and_restart()` to
  pick a new one.
