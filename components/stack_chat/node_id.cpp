#include "node_id.hpp"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace stack_chat {

namespace {
constexpr const char* TAG = "NODE_ID";
constexpr const char* kNsName = "stack_chat";
constexpr const char* kKeyUuid = "node_uuid";
} // namespace

std_compat::expected<std::reference_wrapper<NodeId>, esp_err_t> NodeId::instance() {
    static NodeId s_inst;
    static bool s_loaded = false;
    if (s_loaded) {
        return std::ref(s_inst);
    }
    if (auto r = s_inst.load_or_generate(); !r) {
        return std_compat::unexpected(r.error());
    }
    s_loaded = true;
    return std::ref(s_inst);
}

std::span<const uint8_t, kNodeUuidLen> NodeId::uuid() const {
    return std::span<const uint8_t, kNodeUuidLen>(m_uuid);
}

std_compat::expected<void, esp_err_t> NodeId::load_or_generate() {
    nvs_handle_t h;
    esp_err_t err = nvs_open(kNsName, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %d", err);
        return std_compat::unexpected(err);
    }

    size_t size = m_uuid.size();
    err = nvs_get_blob(h, kKeyUuid, m_uuid.data(), &size);
    if (err == ESP_OK && size == m_uuid.size()) {
        nvs_close(h);
        ESP_LOGI(TAG, "loaded uuid from NVS");
        return {};
    }

    // Generate new UUID and persist.
    esp_fill_random(m_uuid.data(), m_uuid.size());
    err = nvs_set_blob(h, kKeyUuid, m_uuid.data(), m_uuid.size());
    if (err != ESP_OK) {
        nvs_close(h);
        ESP_LOGE(TAG, "nvs_set_blob failed: %d", err);
        return std_compat::unexpected(err);
    }
    err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_commit failed: %d", err);
        return std_compat::unexpected(err);
    }
    ESP_LOGI(TAG, "generated new uuid");
    return {};
}

std_compat::expected<void, esp_err_t> NodeId::regenerate_and_restart() {
    nvs_handle_t h;
    if (esp_err_t err = nvs_open(kNsName, NVS_READWRITE, &h); err == ESP_OK) {
        (void)nvs_erase_key(h, kKeyUuid);
        (void)nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "uuid erased, restarting");
    esp_restart();
}

} // namespace stack_chat
