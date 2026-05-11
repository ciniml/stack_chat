#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "esp_err.h"

#include "expected.hpp"

namespace stack_chat {

inline constexpr size_t kNodeUuidLen = 8;
using NodeUuid = std::array<uint8_t, kNodeUuidLen>;

class NodeId {
public:
    static std_compat::expected<NodeId*, esp_err_t> instance();

    std::span<const uint8_t, kNodeUuidLen> uuid() const;

    // Erase the persisted UUID, regenerate a fresh random one, then reboot.
    // Never returns on success.
    std_compat::expected<void, esp_err_t> regenerate_and_restart();

    NodeId(const NodeId&) = delete;
    NodeId& operator=(const NodeId&) = delete;

private:
    NodeId() = default;
    std_compat::expected<void, esp_err_t> load_or_generate();

    NodeUuid m_uuid{};
};

} // namespace stack_chat
