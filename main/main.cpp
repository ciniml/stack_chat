#include <array>
#include <chrono>
#include <span>

#include "esp_log.h"
#include "nvs_flash.h"

#include "ble_mesh_example_init.h"

#include "board.hpp"
#include "mesh_node.hpp"
#include "vendor_model.hpp"

using namespace std::chrono_literals;

namespace {
constexpr const char* TAG = "APP";

void init_nvs() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}
} // namespace

extern "C" void app_main() {
    ESP_LOGI(TAG, "atom_ble_mesh starting");

    init_nvs();

    auto board_r = atom::Board::instance();
    if (!board_r) {
        ESP_LOGE(TAG, "Board init failed: %d", board_r.error());
        return;
    }
    atom::Board* board = *board_r;

    // Pre-provisioning: solid green.
    (void)board->set_led(atom::LedColor::Green);

    if (auto err = bluetooth_init(); err != ESP_OK) {
        ESP_LOGE(TAG, "bluetooth_init failed: %d", err);
        return;
    }

    atom::mesh::InitConfig cfg{
        .on_vendor_recv =
            [board](uint16_t src, std::span<const uint8_t> payload) {
                ESP_LOGI(TAG, "vendor recv from 0x%04x len=%u", src, static_cast<unsigned>(payload.size()));
                (void)board->blink_once(atom::LedColor::White, 100ms);
            },
        .on_prov_complete =
            [board]() {
                ESP_LOGI(TAG, "provisioning complete");
                (void)board->set_led(atom::LedColor::Off);
            },
        .on_onoff_changed =
            [board](uint8_t on) { (void)board->set_led(on ? atom::LedColor::Yellow : atom::LedColor::Off); },
    };

    if (auto r = atom::mesh::init(std::move(cfg)); !r) {
        ESP_LOGE(TAG, "mesh init failed: %d", r.error());
        return;
    }

    board->set_button_callback([](atom::ButtonEvent e) {
        if (e == atom::ButtonEvent::LongPress) {
            ESP_LOGW(TAG, "button long-press → factory reset");
            (void)atom::mesh::factory_reset();
        } else {
            constexpr std::array<uint8_t, 4> payload{0xDE, 0xAD, 0xBE, 0xEF};
            ESP_LOGI(TAG, "button short-press → vendor publish");
            if (auto r = atom::mesh::publish_vendor(payload); !r) {
                ESP_LOGW(TAG, "publish_vendor failed: %d", r.error());
            }
        }
    });
}
