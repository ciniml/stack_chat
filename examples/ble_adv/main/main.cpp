#include <chrono>

#include "esp_log.h"
#include "nvs_flash.h"

#include "ble_adv.hpp"
#include "board.hpp"
#include "frame.hpp"
#include "node_id.hpp"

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

void log_uuid(const char* label, std::span<const uint8_t, stack_chat::kNodeUuidLen> uuid) {
    ESP_LOGI(TAG, "%s: %02x %02x %02x %02x %02x %02x %02x %02x", label, uuid[0], uuid[1], uuid[2], uuid[3], uuid[4],
             uuid[5], uuid[6], uuid[7]);
}
} // namespace

extern "C" void app_main() {
    ESP_LOGI(TAG, "atom_ble_adv starting");

    init_nvs();

    auto board_r = atom::Board::instance();
    if (!board_r) {
        ESP_LOGE(TAG, "Board init failed: %d", board_r.error());
        return;
    }
    atom::Board* board = *board_r;
    (void)board->set_led(atom::LedColor::Green);

    auto node_r = stack_chat::NodeId::instance();
    if (!node_r) {
        ESP_LOGE(TAG, "NodeId init failed: %d", node_r.error());
        return;
    }
    stack_chat::NodeId& node = node_r->get();
    log_uuid("local uuid", node.uuid());

    stack_chat::BleAdvConfig cfg{
        .node_uuid = stack_chat::NodeUuid{},
        .on_peer_event =
            [board](const stack_chat::PeerInfo& peer, stack_chat::MsgType type, std::span<const uint8_t> text,
                    stack_chat::PeerTable::ObserveResult result) {
                using R = stack_chat::PeerTable::ObserveResult;
                if (result == R::Ignored) {
                    return; // duplicate of a frame we already accepted
                }
                const auto& u = peer.uuid;
                const unsigned seq = static_cast<unsigned>(peer.last_seq);
                const int txt_len = static_cast<int>(text.size());
                const auto* txt_ptr = reinterpret_cast<const char*>(text.data());
                const char* recovered = (result == R::GapFilled) ? " (recovered)" : "";

                if (result == R::NewPeer) {
                    ESP_LOGI(TAG, "new peer %02x%02x%02x%02x%02x%02x%02x%02x seq=%u rssi=%d", u[0], u[1], u[2], u[3],
                             u[4], u[5], u[6], u[7], seq, peer.last_rssi_dbm);
                }
                switch (type) {
                case stack_chat::MsgType::ButtonPress:
                    ESP_LOGI(TAG,
                             "rx ButtonPress%s from %02x%02x%02x%02x%02x%02x%02x%02x seq=%u rssi=%d len=%d \"%.*s\"",
                             recovered, u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], seq, peer.last_rssi_dbm,
                             txt_len, txt_len, txt_ptr);
                    (void)board->blink_once(atom::LedColor::White, 150ms);
                    break;
                case stack_chat::MsgType::RandomChat:
                    ESP_LOGI(TAG,
                             "rx RandomChat%s from %02x%02x%02x%02x%02x%02x%02x%02x seq=%u rssi=%d len=%d \"%.*s\"",
                             recovered, u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], seq, peer.last_rssi_dbm,
                             txt_len, txt_len, txt_ptr);
                    (void)board->blink_once(atom::LedColor::Yellow, 150ms);
                    break;
                default:
                    break;
                }
            },
    };
    std::copy(node.uuid().begin(), node.uuid().end(), cfg.node_uuid.begin());

    auto adv_r = stack_chat::BleAdv::init(std::move(cfg));
    if (!adv_r) {
        ESP_LOGE(TAG, "BleAdv init failed: %d", adv_r.error());
        return;
    }
    stack_chat::BleAdv& adv = adv_r->get();

    (void)board->set_led(atom::LedColor::Off);

    board->set_button_callback([&adv, &node, board](atom::ButtonEvent e) {
        if (e == atom::ButtonEvent::LongPress) {
            ESP_LOGW(TAG, "long-press → factory reset");
            (void)node.regenerate_and_restart();
        } else {
            ESP_LOGI(TAG, "short-press → ButtonPress burst");
            (void)board->blink_once(atom::LedColor::Blue, 80ms);
            (void)adv.send_button_press();
        }
    });
}
