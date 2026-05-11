#pragma once

#include <array>
#include <chrono>
#include <cstdint>

#include "node_id.hpp"
#include "sdkconfig.h"

namespace stack_chat {

struct PeerInfo {
    NodeUuid uuid{};
    uint32_t last_seq = 0; // newest seq seen from this peer
    uint32_t prev_seq = 0; // second-newest seq (filled either by natural
                           // history or by a SCAN_RESP we just recovered)
    bool has_prev = false;
    int64_t last_seen_us = 0;
    int8_t last_rssi_dbm = 0;
    bool in_use = false;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // duplicate of last_seq or prev_seq — already accepted
        NewPeer,    // first time we hear this uuid
        NewMessage, // known peer, seq is newer than last_seq (forward progress)
        GapFilled,  // older than last_seq but newer than prev_seq — recovered
                    // via SCAN_RESP filling a missed-message gap
    };

    ObserveResult observe(const NodeUuid& uuid, uint32_t seq, int8_t rssi);
    void purge_stale(std::chrono::milliseconds timeout);
    size_t size() const;

    // For diagnostics: copy out a snapshot.
    std::array<PeerInfo, CONFIG_STACK_CHAT_PEER_TABLE_SIZE> snapshot() const;

private:
    PeerInfo* find_slot(const NodeUuid& uuid);
    PeerInfo* evict_oldest();

    std::array<PeerInfo, CONFIG_STACK_CHAT_PEER_TABLE_SIZE> m_peers{};
};

} // namespace stack_chat
