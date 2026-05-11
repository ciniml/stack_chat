#pragma once

#include <array>
#include <cstdint>
#include "expected.hpp"
#include <functional>
#include <span>

#include "esp_ble_mesh_defs.h"
#include "esp_err.h"
#include "sdkconfig.h"

namespace atom::mesh {

inline constexpr uint16_t kVendorCid = CONFIG_ATOM_VENDOR_CID;
inline constexpr uint16_t kVendorModelIdServer = CONFIG_ATOM_VENDOR_MODEL_ID_SERVER;
inline constexpr uint16_t kVendorModelIdClient = CONFIG_ATOM_VENDOR_MODEL_ID_CLIENT;
inline constexpr size_t kVendorPayloadMax = CONFIG_ATOM_VENDOR_PAYLOAD_MAX;

inline constexpr uint32_t kOpcodeSend = ESP_BLE_MESH_MODEL_OP_3(0x00, kVendorCid);
inline constexpr uint32_t kOpcodeStatus = ESP_BLE_MESH_MODEL_OP_3(0x01, kVendorCid);

using VendorReceiveCallback = std::function<void(uint16_t src_addr, std::span<const uint8_t>)>;

// Backing storage for the two vendor models (server, client). Exposed so the mesh
// composition can reference the *same* model_t instances that the rest of the code
// operates on. Defined in vendor_model.cpp.
inline constexpr size_t g_vendor_model_count = 2;
extern esp_ble_mesh_model_t g_vendor_models[g_vendor_model_count];

class VendorModel {
public:
    static VendorModel& instance();

    esp_ble_mesh_model_t* server_model_ptr();
    esp_ble_mesh_model_t* client_model_ptr();

    void set_receive_callback(VendorReceiveCallback cb);

    // Publish via Vendor Client model. The client model's publish address must be
    // configured (e.g. to a group or 0xFFFF) by the provisioner before this works.
    std_compat::expected<void, esp_err_t> publish(std::span<const uint8_t> payload);

    // Dispatch a received vendor message to the receive callback.
    void dispatch_recv(uint16_t src_addr, std::span<const uint8_t> payload);

    VendorModel(const VendorModel&) = delete;
    VendorModel& operator=(const VendorModel&) = delete;

private:
    VendorModel();
    VendorReceiveCallback m_cb;
};

} // namespace atom::mesh
