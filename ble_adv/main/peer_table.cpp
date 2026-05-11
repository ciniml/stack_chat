#include "peer_table.hpp"

#include "esp_timer.h"

namespace atom::adv {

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

PeerTable::ObserveResult PeerTable::observe(const NodeUuid& uuid, uint32_t seq, int8_t rssi) {
    const int64_t now = esp_timer_get_time();
    if (PeerInfo* p = find_slot(uuid); p != nullptr) {
        // Newer seq numbers in 32-bit wraparound sense: treat seq != last as new.
        // Replays of the *same* seq (same burst) are ignored.
        if (seq == p->last_seq) {
            p->last_seen_us = now;
            p->last_rssi_dbm = rssi;
            return ObserveResult::Ignored;
        }
        p->last_seq = seq;
        p->last_seen_us = now;
        p->last_rssi_dbm = rssi;
        return ObserveResult::NewMessage;
    }
    PeerInfo* p = evict_oldest();
    p->uuid = uuid;
    p->last_seq = seq;
    p->last_seen_us = now;
    p->last_rssi_dbm = rssi;
    p->in_use = true;
    return ObserveResult::NewPeer;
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

std::array<PeerInfo, CONFIG_ATOM_PEER_TABLE_SIZE> PeerTable::snapshot() const {
    return m_peers;
}

} // namespace atom::adv
