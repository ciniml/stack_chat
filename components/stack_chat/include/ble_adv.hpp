#pragma once

#include <chrono>
#include <functional>
#include <span>
#include <utility>

#include "esp_err.h"

#include "expected.hpp"
// std::reference_wrapper for the return type of init().
// (`<functional>` already pulled in above for std::function.)
#include "frame.hpp"
#include "node_id.hpp"
#include "peer_table.hpp"

namespace stack_chat {

// Receiver callback. `text` is a view into the on-wire text payload (UTF-8,
// not null-terminated). Valid only for the duration of the callback; copy
// if you need to outlive it.
using PeerEventCallback =
    std::function<void(const PeerInfo& peer, MsgType type, std::span<const uint8_t> text, PeerTable::ObserveResult)>;

struct BleAdvConfig {
    NodeUuid node_uuid;
    PeerEventCallback on_peer_event;
};

class BleAdv {
public:
    // On success, returns a std::reference_wrapper to the process-wide
    // singleton. Use .get() (or implicit conversion) to obtain a BleAdv&;
    // the underlying object stays valid for the lifetime of the program.
    static std_compat::expected<std::reference_wrapper<BleAdv>, esp_err_t> init(BleAdvConfig cfg);

    // Trigger one `Hello` burst — a node-self-announcement to nearby peers.
    // Safe to call from any task.
    std_compat::expected<void, esp_err_t> send_hello();

    // Random-chat scheduling window. Each scheduled chat picks a uniform random
    // delay from [min, max] ms. Values are clamped to [1, 600000] ms; if the
    // caller passes min > max the two get swapped. Takes effect on the next
    // scheduling decision (the pending wait is not interrupted).
    void set_random_chat_range(std::chrono::milliseconds min, std::chrono::milliseconds max);
    std::pair<std::chrono::milliseconds, std::chrono::milliseconds> random_chat_range() const;

    // Peer-entry expiry. Should be >= random_chat_max with some margin so peers
    // don't disappear during a single quiet interval. Clamped to [1000, 600000] ms.
    // Takes effect on the next purge cycle.
    void set_peer_timeout(std::chrono::milliseconds timeout);
    std::chrono::milliseconds peer_timeout() const;

    BleAdv(const BleAdv&) = delete;
    BleAdv& operator=(const BleAdv&) = delete;

private:
    BleAdv() = default;
};

} // namespace stack_chat
