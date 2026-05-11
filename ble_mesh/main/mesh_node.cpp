#include "mesh_node.hpp"

#include <cinttypes>
#include <cstring>

#include "esp_ble_mesh_common_api.h"
#include "esp_ble_mesh_config_model_api.h"
#include "esp_ble_mesh_generic_model_api.h"
#include "esp_ble_mesh_local_data_operation_api.h"
#include "esp_ble_mesh_networking_api.h"
#include "esp_ble_mesh_provisioning_api.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "ble_mesh_example_init.h"
#include "vendor_model.hpp"

namespace atom::mesh {

namespace {

constexpr const char* TAG = "MESH_NODE";

uint8_t g_dev_uuid[ESP_BLE_MESH_OCTET16_LEN] = {0xA7, 0x05};

esp_ble_mesh_cfg_srv_t g_config_server = {
    .net_transmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .relay = ESP_BLE_MESH_RELAY_ENABLED,
    .relay_retransmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .beacon = ESP_BLE_MESH_BEACON_ENABLED,
#if defined(CONFIG_BLE_MESH_GATT_PROXY_SERVER)
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_ENABLED,
#else
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_NOT_SUPPORTED,
#endif
#if defined(CONFIG_BLE_MESH_FRIEND)
    .friend_state = ESP_BLE_MESH_FRIEND_ENABLED,
#else
    .friend_state = ESP_BLE_MESH_FRIEND_NOT_SUPPORTED,
#endif
    .default_ttl = 7,
};

ESP_BLE_MESH_MODEL_PUB_DEFINE(g_onoff_pub, 2 + 3, ROLE_NODE);
esp_ble_mesh_gen_onoff_srv_t g_onoff_server = {
    .rsp_ctrl =
        {
            .get_auto_rsp = ESP_BLE_MESH_SERVER_AUTO_RSP,
            .set_auto_rsp = ESP_BLE_MESH_SERVER_AUTO_RSP,
        },
};

esp_ble_mesh_model_t g_root_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&g_config_server),
    ESP_BLE_MESH_MODEL_GEN_ONOFF_SRV(&g_onoff_pub, &g_onoff_server),
};

esp_ble_mesh_elem_t g_elements[] = {
    ESP_BLE_MESH_ELEMENT(0, g_root_models, g_vendor_models),
};

esp_ble_mesh_comp_t g_composition = {
    .cid = kVendorCid,
    .element_count = ARRAY_SIZE(g_elements),
    .elements = g_elements,
};

esp_ble_mesh_prov_t g_provision = {
    .uuid = g_dev_uuid,
    .output_size = 0,
    .output_actions = 0,
};

InitConfig g_cfg{};

void on_provisioning_event(esp_ble_mesh_prov_cb_event_t event, esp_ble_mesh_prov_cb_param_t* param) {
    switch (event) {
    case ESP_BLE_MESH_PROV_REGISTER_COMP_EVT:
        ESP_LOGI(TAG, "PROV_REGISTER_COMP, err=%d", param->prov_register_comp.err_code);
        break;
    case ESP_BLE_MESH_NODE_PROV_ENABLE_COMP_EVT:
        ESP_LOGI(TAG, "PROV_ENABLE_COMP, err=%d", param->node_prov_enable_comp.err_code);
        break;
    case ESP_BLE_MESH_NODE_PROV_LINK_OPEN_EVT:
        ESP_LOGI(TAG, "PROV_LINK_OPEN, bearer %s",
                 param->node_prov_link_open.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        break;
    case ESP_BLE_MESH_NODE_PROV_LINK_CLOSE_EVT:
        ESP_LOGI(TAG, "PROV_LINK_CLOSE, bearer %s",
                 param->node_prov_link_close.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        break;
    case ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT:
        ESP_LOGI(TAG, "PROV_COMPLETE net_idx=0x%04x addr=0x%04x flags=0x%02x iv=0x%08" PRIx32,
                 param->node_prov_complete.net_idx, param->node_prov_complete.addr, param->node_prov_complete.flags,
                 param->node_prov_complete.iv_index);
        if (g_cfg.on_prov_complete) {
            g_cfg.on_prov_complete();
        }
        break;
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        ESP_LOGI(TAG, "PROV_RESET");
        break;
    default:
        break;
    }
}

void on_config_server_event(esp_ble_mesh_cfg_server_cb_event_t event, esp_ble_mesh_cfg_server_cb_param_t* param) {
    if (event != ESP_BLE_MESH_CFG_SERVER_STATE_CHANGE_EVT) {
        return;
    }
    switch (param->ctx.recv_op) {
    case ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD:
        ESP_LOGI(TAG, "APP_KEY_ADD net_idx=0x%04x app_idx=0x%04x", param->value.state_change.appkey_add.net_idx,
                 param->value.state_change.appkey_add.app_idx);
        break;
    case ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND:
        ESP_LOGI(TAG, "MODEL_APP_BIND elem=0x%04x app_idx=0x%04x cid=0x%04x mod_id=0x%04x",
                 param->value.state_change.mod_app_bind.element_addr, param->value.state_change.mod_app_bind.app_idx,
                 param->value.state_change.mod_app_bind.company_id, param->value.state_change.mod_app_bind.model_id);
        break;
    case ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD:
        ESP_LOGI(TAG, "MODEL_SUB_ADD elem=0x%04x sub=0x%04x cid=0x%04x mod_id=0x%04x",
                 param->value.state_change.mod_sub_add.element_addr, param->value.state_change.mod_sub_add.sub_addr,
                 param->value.state_change.mod_sub_add.company_id, param->value.state_change.mod_sub_add.model_id);
        break;
    default:
        break;
    }
}

void on_generic_server_event(esp_ble_mesh_generic_server_cb_event_t event,
                             esp_ble_mesh_generic_server_cb_param_t* param) {
    ESP_LOGI(TAG, "generic event=0x%02x op=0x%04" PRIx32 " src=0x%04x dst=0x%04x", event, param->ctx.recv_op,
             param->ctx.addr, param->ctx.recv_dst);

    if (event == ESP_BLE_MESH_GENERIC_SERVER_STATE_CHANGE_EVT &&
        (param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET ||
         param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET_UNACK)) {
        uint8_t v = param->value.state_change.onoff_set.onoff;
        ESP_LOGI(TAG, "onoff=0x%02x", v);
        if (g_cfg.on_onoff_changed) {
            g_cfg.on_onoff_changed(v);
        }
    }
}

void on_custom_model_event(esp_ble_mesh_model_cb_event_t event, esp_ble_mesh_model_cb_param_t* param) {
    switch (event) {
    case ESP_BLE_MESH_MODEL_OPERATION_EVT: {
        const uint32_t op = param->model_operation.opcode;
        if (op == kOpcodeSend) {
            const uint16_t src = param->model_operation.ctx->addr;
            const uint16_t length = param->model_operation.length;
            ESP_LOGI(TAG, "vendor recv from 0x%04x len=%u", src, length);
            VendorModel::instance().dispatch_recv(src, std::span<const uint8_t>(param->model_operation.msg, length));
            // Echo back a STATUS so a client can confirm reception.
            esp_err_t err = esp_ble_mesh_server_model_send_msg(VendorModel::instance().server_model_ptr(),
                                                               param->model_operation.ctx, kOpcodeStatus, length,
                                                               param->model_operation.msg);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "send STATUS failed: %d", err);
            }
        } else if (op == kOpcodeStatus) {
            ESP_LOGI(TAG, "vendor STATUS recv len=%u", param->model_operation.length);
        }
        break;
    }
    case ESP_BLE_MESH_MODEL_SEND_COMP_EVT:
        if (param->model_send_comp.err_code) {
            ESP_LOGE(TAG, "send err opcode=0x%06" PRIx32, param->model_send_comp.opcode);
        }
        break;
    case ESP_BLE_MESH_MODEL_PUBLISH_COMP_EVT:
        if (param->model_publish_comp.err_code) {
            ESP_LOGE(TAG, "publish err code=%d", param->model_publish_comp.err_code);
        }
        break;
    default:
        break;
    }
}

} // namespace

std_compat::expected<void, esp_err_t> init(InitConfig cfg) {
    g_cfg = std::move(cfg);

    VendorModel::instance().set_receive_callback(g_cfg.on_vendor_recv);

    esp_ble_mesh_register_prov_callback(on_provisioning_event);
    esp_ble_mesh_register_config_server_callback(on_config_server_event);
    esp_ble_mesh_register_generic_server_callback(on_generic_server_event);
    esp_ble_mesh_register_custom_model_callback(on_custom_model_event);

    ble_mesh_get_dev_uuid(g_dev_uuid);

    if (auto err = esp_ble_mesh_init(&g_provision, &g_composition); err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ble_mesh_init failed: %d", err);
        return std_compat::unexpected(err);
    }
    if (auto err = esp_ble_mesh_node_prov_enable(
            static_cast<esp_ble_mesh_prov_bearer_t>(ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT));
        err != ESP_OK) {
        ESP_LOGE(TAG, "node_prov_enable failed: %d", err);
        return std_compat::unexpected(err);
    }

    ESP_LOGI(TAG, "BLE Mesh Node initialized");
    return {};
}

std_compat::expected<void, esp_err_t> publish_vendor(std::span<const uint8_t> payload) {
    return VendorModel::instance().publish(payload);
}

std_compat::expected<void, esp_err_t> factory_reset() {
    ESP_LOGW(TAG, "factory reset requested");
    if (auto err = esp_ble_mesh_node_local_reset(); err != ESP_OK) {
        ESP_LOGE(TAG, "node_local_reset failed: %d", err);
        return std_compat::unexpected(err);
    }
    // Give the stack a moment to persist reset state, then restart.
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

uint16_t primary_address() {
    return esp_ble_mesh_get_primary_element_address();
}

} // namespace atom::mesh
