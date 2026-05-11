#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

#include "node_id.hpp"

namespace atom::adv {

inline constexpr uint16_t kCompanyId = 0x02E5; // Espressif
inline constexpr uint8_t kMagic = 0xA7;
inline constexpr uint8_t kVersion = 0x01;

enum class MsgType : uint8_t {
    Heartbeat = 0x01,   // periodic presence beacon, no payload
    ButtonPress = 0x02, // user pressed the button; flags = msg_id (see kMessages)
    RandomChat = 0x03,  // periodic random chatter; flags = msg_id
};

// Catalog of canned messages every node knows. The wire carries only the
// 1-byte index (Frame::flags); the receiver looks the text up locally.
inline constexpr std::array<std::string_view, 8> kMessages = {
    "Hello!", "Beep beep", "Ping?", "Howdy", "Wassup", "How are you?", "Cheers", "Have a nice day",
};
inline constexpr uint8_t kMessageCount = static_cast<uint8_t>(kMessages.size());

inline std::string_view message_text(uint8_t msg_id) {
    if (msg_id >= kMessageCount) {
        return std::string_view{"<unknown>"};
    }
    return kMessages[msg_id];
}

// On-air manufacturer-specific payload (18 bytes).
struct Frame {
    uint16_t company_id; // little-endian on the wire (0x02E5)
    uint8_t magic;       // 0xA7
    uint8_t version;     // 0x01
    NodeUuid uuid;       // 8 bytes
    uint32_t seq;        // little-endian on the wire
    MsgType type;
    uint8_t flags;
};
inline constexpr size_t kFramePayloadLen = 18;

// AD wrapper: [LEN=0x13][TYPE=0xFF][Manufacturer Data: 18 bytes] → 20 bytes total.
inline constexpr size_t kAdLen = 2 + kFramePayloadLen;
inline constexpr uint8_t kAdTypeMfr = 0xFF;

inline std::array<uint8_t, kAdLen> pack_ad(const Frame& f) {
    std::array<uint8_t, kAdLen> out{};
    out[0] = static_cast<uint8_t>(1 + kFramePayloadLen); // AD length = type + payload
    out[1] = kAdTypeMfr;
    out[2] = static_cast<uint8_t>(f.company_id & 0xFF);
    out[3] = static_cast<uint8_t>((f.company_id >> 8) & 0xFF);
    out[4] = f.magic;
    out[5] = f.version;
    std::memcpy(&out[6], f.uuid.data(), kNodeUuidLen);
    out[14] = static_cast<uint8_t>(f.seq & 0xFF);
    out[15] = static_cast<uint8_t>((f.seq >> 8) & 0xFF);
    out[16] = static_cast<uint8_t>((f.seq >> 16) & 0xFF);
    out[17] = static_cast<uint8_t>((f.seq >> 24) & 0xFF);
    out[18] = static_cast<uint8_t>(f.type);
    out[19] = f.flags;
    return out;
}

// Parse the *contents* of an AD entry whose type was already verified to be
// 0xFF (Manufacturer Specific Data). `body` must point at the Company-ID byte.
// Returns std::nullopt if the body is too short or fails the magic/version
// check.
inline std::optional<Frame> parse_mfr_body(std::span<const uint8_t> body) {
    if (body.size() < kFramePayloadLen) {
        return std::nullopt;
    }
    Frame f{};
    f.company_id = static_cast<uint16_t>(body[0] | (body[1] << 8));
    if (f.company_id != kCompanyId) {
        return std::nullopt;
    }
    f.magic = body[2];
    f.version = body[3];
    if (f.magic != kMagic || f.version != kVersion) {
        return std::nullopt;
    }
    std::memcpy(f.uuid.data(), &body[4], kNodeUuidLen);
    f.seq = static_cast<uint32_t>(body[12]) | (static_cast<uint32_t>(body[13]) << 8) |
            (static_cast<uint32_t>(body[14]) << 16) | (static_cast<uint32_t>(body[15]) << 24);
    f.type = static_cast<MsgType>(body[16]);
    f.flags = body[17];
    return f;
}

} // namespace atom::adv
