#include "vendor_model.hpp"

#include <cstring>

#include "esp_ble_mesh_common_api.h"
#include "esp_ble_mesh_networking_api.h"
#include "esp_log.h"

namespace atom::mesh {

namespace {

constexpr const char* TAG = "VENDOR";

// Server accepts SEND.
esp_ble_mesh_model_op_t g_server_ops[] = {
    ESP_BLE_MESH_MODEL_OP(kOpcodeSend, 0),
    ESP_BLE_MESH_MODEL_OP_END,
};

// Client accepts STATUS responses.
esp_ble_mesh_model_op_t g_client_ops[] = {
    ESP_BLE_MESH_MODEL_OP(kOpcodeStatus, 0),
    ESP_BLE_MESH_MODEL_OP_END,
};

// Publication context for the client model. Buffer size = 2-octet opcode header + max payload.
ESP_BLE_MESH_MODEL_PUB_DEFINE(g_client_pub, 2 + kVendorPayloadMax, ROLE_NODE);

} // namespace

// Exposed model array — must be the same memory the stack registers via composition.
// Index 0 = server, index 1 = client. Order matters because callers use these indices.
esp_ble_mesh_model_t g_vendor_models[g_vendor_model_count] = {
    ESP_BLE_MESH_VENDOR_MODEL(kVendorCid, kVendorModelIdServer, g_server_ops, NULL, NULL),
    ESP_BLE_MESH_VENDOR_MODEL(kVendorCid, kVendorModelIdClient, g_client_ops, &g_client_pub, NULL),
};

VendorModel& VendorModel::instance() {
    static VendorModel s_inst;
    return s_inst;
}

VendorModel::VendorModel() = default;

esp_ble_mesh_model_t* VendorModel::server_model_ptr() {
    return &g_vendor_models[0];
}

esp_ble_mesh_model_t* VendorModel::client_model_ptr() {
    return &g_vendor_models[1];
}

void VendorModel::set_receive_callback(VendorReceiveCallback cb) {
    m_cb = std::move(cb);
}

std_compat::expected<void, esp_err_t> VendorModel::publish(std::span<const uint8_t> payload) {
    if (payload.size() > kVendorPayloadMax) {
        return std_compat::unexpected(ESP_ERR_INVALID_SIZE);
    }
    esp_err_t err = esp_ble_mesh_model_publish(client_model_ptr(), kOpcodeSend, static_cast<uint16_t>(payload.size()),
                                               const_cast<uint8_t*>(payload.data()), ROLE_NODE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "publish failed: %d", err);
        return std_compat::unexpected(err);
    }
    return {};
}

void VendorModel::dispatch_recv(uint16_t src_addr, std::span<const uint8_t> payload) {
    if (m_cb) {
        m_cb(src_addr, payload);
    }
}

} // namespace atom::mesh
