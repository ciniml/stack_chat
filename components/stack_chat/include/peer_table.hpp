#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <span>

#include "node_id.hpp"
#include "sdkconfig.h"

namespace stack_chat {

struct PeerInfo {
    NodeUuid uuid{};
    uint32_t last_seq = 0; // newest seq seen from this peer (chatter stream)
    uint32_t prev_seq = 0; // second-newest seq (filled either by natural
                           // history or by an instance-1 frame we recovered)
    bool has_prev = false;
    uint32_t hello_hash = 0; // FNV-1a 32 of the last Hello text seen
    bool has_hello = false;
    int64_t last_seen_us = 0;
    int8_t last_rssi_dbm = 0;
    bool in_use = false;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // duplicate — already accepted (chatter: dup seq; hello: same hash)
        NewPeer,    // first time we hear this uuid
        NewMessage, // chatter: seq advanced past last_seq.
                    // hello: text hash changed since last Hello from this peer
        GapFilled,  // older than last_seq but newer than prev_seq — recovered
                    // via the instance-1 frame filling a missed-message gap
    };

    // Chatter (RandomChat) frames go through observe(), which drives seq-based
    // dedup with gap recovery.
    ObserveResult observe(const NodeUuid& uuid, uint32_t seq, int8_t rssi);

    // Hello frames go through observe_hello(), which dedups by text hash —
    // Hello is continuously re-broadcast so we only want to surface a callback
    // when the content actually changes.
    ObserveResult observe_hello(const NodeUuid& uuid, uint32_t hello_hash, int8_t rssi);

    // Drop peers whose `last_seen_us` is older than `timeout`. Snapshots of
    // the just-evicted peers are written into `lost_out` (up to its capacity)
    // and the number of entries written is returned. If more peers expired
    // than `lost_out` can hold, the surplus are still marked stale but their
    // snapshots are not reported.
    size_t purge_stale(std::chrono::milliseconds timeout, std::span<PeerInfo> lost_out);

    size_t size() const;

    // For diagnostics: copy out a snapshot.
    std::array<PeerInfo, CONFIG_STACK_CHAT_PEER_TABLE_SIZE> snapshot() const;

private:
    PeerInfo* find_slot(const NodeUuid& uuid);
    PeerInfo* evict_oldest();

    std::array<PeerInfo, CONFIG_STACK_CHAT_PEER_TABLE_SIZE> m_peers{};
};

} // namespace stack_chat
