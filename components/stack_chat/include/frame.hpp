#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

#include "node_id.hpp"

namespace stack_chat {

inline constexpr uint16_t kCompanyId = 0x02E5; // Espressif
inline constexpr uint8_t kMagic = 0xA7;
inline constexpr uint8_t kVersion = 0x01; // pre-release, no inter-version compat needed yet

enum class MsgType : uint8_t {
    // 0x01 was Heartbeat in older builds; left intentionally unused so any
    // stragglers with old firmware are silently ignored (version check is the
    // primary filter though).
    Hello = 0x02,      // node announces itself to peers (e.g. on user trigger)
    RandomChat = 0x03, // periodic random chatter (also the boot announcement)
};

// On-wire layout (multi-byte fields little-endian):
//
//   offset  size  field
//   ------  ----  ------------------------------------------
//        0     2  Company ID (0x02E5)
//        2     1  Magic (0xA7)
//        3     1  Version (0x02)
//        4     8  NodeUUID
//       12     4  SeqNum
//       16     1  MsgType      (0x02 Hello / 0x03 RandomChat)
//       17     1  TextLen (N)  — 0..kMaxTextLen
//       18     N  Text bytes   — UTF-8, no terminator
//
inline constexpr size_t kHeaderLen = 18;
inline constexpr size_t kMaxTextLen = 200; // keeps total adv payload <= 254
inline constexpr size_t kMaxFrameLen = kHeaderLen + kMaxTextLen;

// AD wrapper: [LEN][TYPE][header || text]. LEN = 1(type) + frame_len.
inline constexpr size_t kMaxAdLen = 2 + kMaxFrameLen;
inline constexpr uint8_t kAdTypeMfr = 0xFF;

struct Frame {
    NodeUuid uuid;
    uint32_t seq;
    MsgType type;
    std::span<const uint8_t> text; // points into caller-owned buffer; valid for parse scope
};

// Test message catalog. Sender picks one at random and sends its bytes inline.
inline constexpr std::array<std::string_view, 8> kMessages = {
    "Hi!",
    "BLE 5 Coded PHY is fun.",
    "Ping? Are you out there in the radio noise?",
    "Testing extended advertising with a moderately long payload to see how the wire format handles variable length "
    "text.",
    "The quick brown fox jumps over the lazy dog 0123456789",
    "If you can read this transmission, the coded PHY link is alive and well.",
    "Mesh-less swarm: every node speaks the same dialect, no provisioner, no keys, just random ad bursts.",
    "Have a nice day!",
};
inline constexpr uint8_t kMessageCount = static_cast<uint8_t>(kMessages.size());

inline std::string_view message_at(uint8_t idx) {
    return kMessages[idx < kMessageCount ? idx : 0];
}

// FNV-1a 32-bit hash. Used to dedup Hello frames by text payload — Hello is
// re-broadcast continuously, so receivers want to fire the application
// callback only when the content actually changes. The offset basis and prime
// follow the canonical FNV-1a constants.
inline uint32_t fnv1a32(std::span<const uint8_t> data) {
    constexpr uint32_t kFnvOffset = 0x811C9DC5u;
    constexpr uint32_t kFnvPrime = 0x01000193u;
    uint32_t h = kFnvOffset;
    for (uint8_t b : data) {
        h ^= b;
        h *= kFnvPrime;
    }
    return h;
}

// Packed AD entry (LEN + TYPE + frame). `len` is the total bytes used.
struct PackedAd {
    std::array<uint8_t, kMaxAdLen> bytes{};
    size_t len = 0;
};

inline PackedAd pack_ad(MsgType type, uint32_t seq, const NodeUuid& uuid, std::span<const uint8_t> text) {
    PackedAd out;
    const size_t text_len = text.size() > kMaxTextLen ? kMaxTextLen : text.size();
    const size_t frame_len = kHeaderLen + text_len;
    out.bytes[0] = static_cast<uint8_t>(1 + frame_len); // AD length = 1(type) + frame
    out.bytes[1] = kAdTypeMfr;
    out.bytes[2] = static_cast<uint8_t>(kCompanyId & 0xFF);
    out.bytes[3] = static_cast<uint8_t>((kCompanyId >> 8) & 0xFF);
    out.bytes[4] = kMagic;
    out.bytes[5] = kVersion;
    std::memcpy(&out.bytes[6], uuid.data(), kNodeUuidLen);
    out.bytes[14] = static_cast<uint8_t>(seq & 0xFF);
    out.bytes[15] = static_cast<uint8_t>((seq >> 8) & 0xFF);
    out.bytes[16] = static_cast<uint8_t>((seq >> 16) & 0xFF);
    out.bytes[17] = static_cast<uint8_t>((seq >> 24) & 0xFF);
    out.bytes[18] = static_cast<uint8_t>(type);
    out.bytes[19] = static_cast<uint8_t>(text_len);
    if (text_len > 0) {
        std::memcpy(&out.bytes[20], text.data(), text_len);
    }
    out.len = 2 + frame_len;
    return out;
}

// Parse the *contents* of an AD entry whose type was already verified to be
// 0xFF (Manufacturer Specific Data). `body` must point at the Company-ID byte.
// On success, returned Frame::text points into `body` and is valid only for
// the lifetime of `body`.
inline std::optional<Frame> parse_mfr_body(std::span<const uint8_t> body) {
    if (body.size() < kHeaderLen) {
        return std::nullopt;
    }
    const uint16_t cid = static_cast<uint16_t>(body[0] | (body[1] << 8));
    if (cid != kCompanyId) {
        return std::nullopt;
    }
    if (body[2] != kMagic || body[3] != kVersion) {
        return std::nullopt;
    }
    Frame f{};
    std::memcpy(f.uuid.data(), &body[4], kNodeUuidLen);
    f.seq = static_cast<uint32_t>(body[12]) | (static_cast<uint32_t>(body[13]) << 8) |
            (static_cast<uint32_t>(body[14]) << 16) | (static_cast<uint32_t>(body[15]) << 24);
    f.type = static_cast<MsgType>(body[16]);
    const uint8_t text_len = body[17];
    if (kHeaderLen + text_len > body.size()) {
        return std::nullopt; // text_len lies about payload size
    }
    if (text_len > 0) {
        f.text = std::span<const uint8_t>(body.data() + kHeaderLen, text_len);
    }
    return f;
}

} // namespace stack_chat
