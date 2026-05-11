#pragma once

#include <functional>
#include <span>

#include "esp_err.h"

#include "expected.hpp"
#include "frame.hpp"
#include "node_id.hpp"
#include "peer_table.hpp"

namespace atom::adv {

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
    static atom::expected<BleAdv*, esp_err_t> init(BleAdvConfig cfg);

    // Trigger a button-press burst. Safe to call from any task.
    atom::expected<void, esp_err_t> send_button_press();

    BleAdv(const BleAdv&) = delete;
    BleAdv& operator=(const BleAdv&) = delete;

private:
    BleAdv() = default;
};

} // namespace atom::adv
