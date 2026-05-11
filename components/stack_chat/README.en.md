# `stack_chat` — connection-less BLE encounter gossip

> 日本語版: [README.md](README.md)

A tiny BLE-only "swarm chat" component for ESP-IDF. Every node broadcasts a
short text frame over **BLE 5 Extended Advertising on Coded PHY**, and every
node passively scans for the same kind of frame from peers. There is no
provisioner, no GATT connection, no key exchange — just adverts in the air.

Senders run **three parallel advertising sets**:

- **Instance 0 (current chatter)** — the newest `RandomChat` frame.
- **Instance 1 (previous chatter)** — the previous `RandomChat` frame, so a
  receiver who missed the latest burst can still recover it.
- **Instance 2 (Hello)** — a node-presence beacon. The controller keeps
  re-broadcasting whatever Hello frame was loaded; calling `send_hello()`
  swaps the text.

Receivers dedup `RandomChat` by `(NodeUUID, SeqNum)` and `Hello` by a
**FNV-1a 32-bit hash of the text** — Hello is always on the air, so the
application callback fires only when the hash actually changes.

The component is host-only — it depends on **NimBLE** and the ESP-IDF
`bt`/`nvs_flash`/`esp_timer` components. It will not coexist with a Bluedroid
build in the same firmware.

---

## Features at a glance

- **Connection-less broadcast**: no pairing, no provisioner — power on and
  you're in the swarm
- **Coded PHY by default** (long range, controller picks S=2 or S=8)
- **Persistent 8-byte NodeUUID** (random on first boot, stored in NVS)
- **Three adv sets**: current chatter / previous chatter (one-frame
  redundancy) / continuous Hello beacon
- **Event types**:
  - `Hello` — node-presence beacon on its own continuous adv set. Text is
    swappable via `send_hello()`; receivers fire the callback only when the
    text hash changes.
  - `RandomChat` — 10–60 s random-timer chatter (runtime-tunable).
- **Per-peer dedup**: RandomChat by sequence number with gap recovery,
  Hello by FNV-1a 32-bit text hash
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
  12     4   SeqNum    (little-endian, monotonic per RandomChat push;
                       always 0 for Hello — Hello is hash-deduped)
  16     1   MsgType   (0x02 Hello / 0x03 RandomChat)
  17     1   TextLen   (N, 0..kMaxTextLen)
  18     N   Text      (UTF-8, no terminator)
```

Max payload: 18 + 200 = 218 bytes of frame, fits in the 254-byte Coded PHY
AUX_ADV_IND limit.

### Hello frames (MsgType = 0x02)

`Hello` is a node-presence beacon and behaves differently from the chatter
frames on both the sender and receiver side:

- **Sender**: a Hello frame lives on its own advertising instance 2 (SID=2)
  and the controller **keeps re-broadcasting the same frame** at ~200 ms
  intervals until something replaces it. Call `BleAdv::send_hello()` to pick
  a fresh text and re-pack instance 2's data.
- **SeqNum**: always **0**. Hello is broadcast continuously, so the seq-based
  "progress / gap recovery" concept does not apply. The field is parsed but
  ignored by receivers.
- **Receiver dedup**: the FNV-1a 32-bit hash of `Text[0..TextLen-1]` is
  computed and stored per peer (`NodeUUID`). The `on_peer_event` callback
  fires with `NewMessage` only when the hash differs from the last Hello
  seen from that peer; otherwise the result is `Ignored` (so continuous
  re-broadcasts do not flood the app). The very first frame from a peer
  returns `NewPeer`.
- **Liveness**: receiving a Hello — even when it returns `Ignored` — still
  refreshes the peer's `last_seen_us`. As long as Hello is on the air, peers
  in radio range never time out via `peer_timeout`.
- **Independent from chatter**: Hello does not participate in the seq#
  stream. It flows through `PeerTable::observe_hello` rather than
  `PeerTable::observe`, so the chatter `prev_seq` / `GapFilled` logic is
  untouched.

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
    uint32_t last_seq;     // RandomChat
    uint32_t prev_seq;
    bool     has_prev;
    uint32_t hello_hash;   // FNV-1a 32 of the last Hello text seen
    bool     has_hello;
    int64_t  last_seen_us;
    int8_t   last_rssi_dbm;
    bool     in_use;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // RandomChat: dup seq / Hello: same hash (already seen)
        NewPeer,    // first frame from this UUID
        NewMessage, // RandomChat: seq advanced / Hello: text hash changed
        GapFilled,  // RandomChat only: older than last_seq but newer than
                    // prev_seq (recovered from instance-1 advert)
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

// Fires once per peer when `purge_stale` evicts it after `peer_timeout`
// of silence. The argument is the snapshot taken just before the slot
// was released.
using PeerLostCallback = std::function<void(const PeerInfo& peer)>;

struct BleAdvConfig {
    NodeUuid           node_uuid;
    PeerEventCallback  on_peer_event;
    // Optional. If unset, peer expiry happens silently.
    std::optional<PeerLostCallback> on_peer_lost;
};

class BleAdv {
public:
    // On success returns a std::reference_wrapper to the process-wide
    // singleton; use .get() to obtain a BleAdv&. Valid for the lifetime of
    // the program.
    static std_compat::expected<std::reference_wrapper<BleAdv>, esp_err_t> init(BleAdvConfig cfg);

    // Swap the Hello text. Hello is broadcast continuously on its own adv
    // set; calling this picks a fresh text and pushes it, causing peers in
    // range to see a hash change and fire their `on_peer_event`. Safe to
    // call from any task.
    std_compat::expected<void, esp_err_t> send_hello();

    // Push one RandomChat frame immediately (independent of the regular
    // 10..60 s random timer) and reschedule the next automatic chat. Useful
    // for surfacing user-triggered events as one-shot chatter.
    std_compat::expected<void, esp_err_t> send_random_chat();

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
        using R = stack_chat::PeerTable::ObserveResult;
        if (result == R::Ignored) return;  // drop duplicate re-broadcasts

        const char* kind = (type == stack_chat::MsgType::Hello) ? "Hello" : "RandomChat";
        ESP_LOGI("APP", "%s from %02x%02x... rssi=%d \"%.*s\"",
                 kind, peer.uuid[0], peer.uuid[1], peer.last_rssi_dbm,
                 static_cast<int>(text.size()),
                 reinterpret_cast<const char*>(text.data()));

        if (type == stack_chat::MsgType::Hello && result == R::NewMessage) {
            // Known peer's Hello text just changed (FNV-1a 32 hash shifted).
            ESP_LOGI("APP", "  hello hash=%08x", static_cast<unsigned>(peer.hello_hash));
        }
    };

    // 3b) Optional: get notified when a peer goes silent past peer_timeout.
    //     The field is std::optional so you can leave it unset.
    cfg.on_peer_lost = [](const stack_chat::PeerInfo& peer) {
        ESP_LOGW("APP", "peer lost %02x%02x... (last rssi=%d)",
                 peer.uuid[0], peer.uuid[1], peer.last_rssi_dbm);
    };

    // 4) Start advertising + scanning. Spawns an internal FreeRTOS task that
    //    schedules RandomChat sends and drives the dedup table purge.
    auto& adv = stack_chat::BleAdv::init(std::move(cfg))->get();

    // 5) Optional: emit a one-shot RandomChat (e.g. on a button press), or
    //    swap the Hello text — peers will see the change on their next
    //    observation.
    //    adv.send_random_chat();
    //    adv.send_hello();

    // 6) Optional: tighten or relax timing at runtime.
    //    adv.set_random_chat_range(2s, 5s);
    //    adv.set_peer_timeout(30s);
}
```

### `on_peer_lost` notes

- Invoked from inside `purge_stale`, which runs every `peer_timeout / 2`
  (~45 s by default). A silent peer is therefore evicted between
  `peer_timeout` and `peer_timeout * 1.5` after it last broadcast.
- The continuous Hello beacon refreshes `last_seen_us` on every parse via
  `observe_hello`, so an in-range peer never expires. `on_peer_lost` fires
  when a peer actually leaves radio range / powers down, or when running
  alongside older firmware that does not emit Hello.
- If the peer comes back, its slot is reused and the application is notified
  again through `on_peer_event` with `NewPeer`. Pairing `on_peer_lost` with
  the next `NewPeer` on the same UUID is the way to track reconnects.
- The callback runs on the internal `atom_adv_tx` task (stack 4 KB). The
  peer mutex has already been released, so it is safe to call back into the
  `BleAdv` API. Dispatch any long blocking work (network I/O etc.) to a
  separate task.

### Lifecycle summary

| Phase | Who | What |
|---|---|---|
| Boot | caller | `nvs_flash_init()` |
| Boot | caller | `NodeId::instance()` — first call may generate + persist |
| Boot | caller | `BleAdv::init(cfg)` — brings up NimBLE. Loads initial `RandomChat` onto adv instance 0 and an initial `Hello` onto adv instance 2 (both start broadcasting), opens the scan. |
| Background | component | random timer fires at 10–60 s (default) → push a fresh `RandomChat` frame, rotating the previous one onto adv instance 1 |
| Background | component | adv instance 2 keeps re-broadcasting the current `Hello` at the configured interval |
| Background | component | `purge_stale` runs every `peer_timeout / 2` to drop silent peers. If `on_peer_lost` is set, it is fired once per evicted peer. |
| Event | caller | `send_hello()` — replaces the Hello text on adv instance 2 with a fresh random pick; peers detect the hash change |
| Event | caller | `send_random_chat()` — pushes one RandomChat frame immediately and reschedules the next automatic chat |
| RX | component | `RandomChat` goes through `PeerTable::observe` (seq dedup); `Hello` goes through `PeerTable::observe_hello` (hash dedup); the result is forwarded to `on_peer_event` |

### Frame text

The sender currently picks a random pre-canned message from `kMessages` in
[frame.hpp](frame.hpp) for both `Hello` and `RandomChat` (Hello avoids
re-picking the same text two times in a row so the receiver-side hash dedup
actually fires after each rotation). There is no public API yet to inject a
custom text; if you want one, add an overload of `send_hello()` taking a
`std::string_view` and wire it through `push_hello_data()` / `push_adv_data()`
in `ble_adv.cpp`.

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
