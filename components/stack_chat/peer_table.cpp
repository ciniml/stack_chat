#include "peer_table.hpp"

#include "esp_timer.h"

namespace stack_chat {

PeerInfo* PeerTable::find_slot(const NodeUuid& uuid) {
    for (auto& p : m_peers) {
        if (p.in_use && p.uuid == uuid) {
            return &p;
        }
    }
    return nullptr;
}

PeerInfo* PeerTable::evict_oldest() {
    PeerInfo* victim = nullptr;
    for (auto& p : m_peers) {
        if (!p.in_use) {
            return &p;
        }
        if (victim == nullptr || p.last_seen_us < victim->last_seen_us) {
            victim = &p;
        }
    }
    return victim;
}

// Signed 32-bit comparison: returns true iff `a` is strictly newer than `b`
// when both are treated as monotonic counters that can wrap around 2^32.
static bool seq_newer(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) > 0;
}

PeerTable::ObserveResult PeerTable::observe(const NodeUuid& uuid, uint32_t seq, int8_t rssi) {
    const int64_t now = esp_timer_get_time();
    PeerInfo* p = find_slot(uuid);
    if (p == nullptr) {
        p = evict_oldest();
        p->uuid = uuid;
        p->last_seq = seq;
        p->prev_seq = 0;
        p->has_prev = false;
        p->last_seen_us = now;
        p->last_rssi_dbm = rssi;
        p->in_use = true;
        return ObserveResult::NewPeer;
    }

    // Always refresh liveness/RSSI so the peer stays in the table.
    p->last_seen_us = now;
    p->last_rssi_dbm = rssi;

    if (seq == p->last_seq) {
        return ObserveResult::Ignored; // burst replay of the current frame
    }
    if (p->has_prev && seq == p->prev_seq) {
        return ObserveResult::Ignored; // already accepted via SCAN_RESP
    }

    if (seq_newer(seq, p->last_seq)) {
        // Forward progress. Demote the old last_seq into prev_seq so a future
        // SCAN_RESP carrying that seq is deduped.
        p->prev_seq = p->last_seq;
        p->has_prev = true;
        p->last_seq = seq;
        return ObserveResult::NewMessage;
    }

    // Older than last_seq. Only treat as a gap-fill if it's newer than what we
    // already have in prev_seq; otherwise it's an out-of-order replay we'll
    // ignore.
    if (!p->has_prev || seq_newer(seq, p->prev_seq)) {
        p->prev_seq = seq;
        p->has_prev = true;
        return ObserveResult::GapFilled;
    }
    return ObserveResult::Ignored;
}

void PeerTable::purge_stale(std::chrono::milliseconds timeout) {
    const int64_t now = esp_timer_get_time();
    const int64_t timeout_us = static_cast<int64_t>(timeout.count()) * 1000;
    for (auto& p : m_peers) {
        if (p.in_use && (now - p.last_seen_us) > timeout_us) {
            p.in_use = false;
        }
    }
}

size_t PeerTable::size() const {
    size_t n = 0;
    for (const auto& p : m_peers) {
        if (p.in_use) {
            ++n;
        }
    }
    return n;
}

std::array<PeerInfo, CONFIG_STACK_CHAT_PEER_TABLE_SIZE> PeerTable::snapshot() const {
    return m_peers;
}

} // namespace stack_chat
