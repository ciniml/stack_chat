#pragma once

#include <cstdint>
#include "expected.hpp"
#include <functional>
#include <span>

#include "esp_err.h"

#include "vendor_model.hpp"

namespace atom::mesh {

struct InitConfig {
    VendorReceiveCallback on_vendor_recv;
    std::function<void()> on_prov_complete;
    std::function<void(uint8_t)> on_onoff_changed;
};

std_compat::expected<void, esp_err_t> init(InitConfig cfg);
std_compat::expected<void, esp_err_t> publish_vendor(std::span<const uint8_t> payload);
std_compat::expected<void, esp_err_t> factory_reset();
uint16_t primary_address();

} // namespace atom::mesh
