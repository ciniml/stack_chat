#pragma once

#include <expected>
#include <functional>
#include <span>

#include "esp_err.h"

#include "frame.hpp"
#include "node_id.hpp"
#include "peer_table.hpp"

namespace atom::adv {

// Receiver callback. `flags` carries the Frame.flags byte from the wire, which
// holds the message-table index (msg_id) for ButtonPress / RandomChat frames.
using PeerEventCallback =
    std::function<void(const PeerInfo& peer, MsgType type, uint8_t flags, PeerTable::ObserveResult)>;

struct BleAdvConfig {
    NodeUuid node_uuid;
    PeerEventCallback on_peer_event;
};

class BleAdv {
public:
    static std::expected<BleAdv*, esp_err_t> init(BleAdvConfig cfg);

    // Trigger a button-press burst. Safe to call from any task.
    std::expected<void, esp_err_t> send_button_press();

    BleAdv(const BleAdv&) = delete;
    BleAdv& operator=(const BleAdv&) = delete;

private:
    BleAdv() = default;
};

} // namespace atom::adv
