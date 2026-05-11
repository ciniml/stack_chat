#pragma once

#include <array>
#include <chrono>
#include <cstdint>

#include "node_id.hpp"
#include "sdkconfig.h"

namespace atom::adv {

struct PeerInfo {
    NodeUuid uuid{};
    uint32_t last_seq = 0;
    int64_t last_seen_us = 0;
    int8_t last_rssi_dbm = 0;
    bool in_use = false;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // duplicate (uuid, seq) — already seen
        NewPeer,    // first time we hear this uuid
        NewMessage, // known peer, seq advanced
    };

    ObserveResult observe(const NodeUuid& uuid, uint32_t seq, int8_t rssi);
    void purge_stale(std::chrono::milliseconds timeout);
    size_t size() const;

    // For diagnostics: copy out a snapshot.
    std::array<PeerInfo, CONFIG_ATOM_PEER_TABLE_SIZE> snapshot() const;

private:
    PeerInfo* find_slot(const NodeUuid& uuid);
    PeerInfo* evict_oldest();

    std::array<PeerInfo, CONFIG_ATOM_PEER_TABLE_SIZE> m_peers{};
};

} // namespace atom::adv
