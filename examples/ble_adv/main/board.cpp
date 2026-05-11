#include "board.hpp"

#include <atomic>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "sdkconfig.h"

namespace atom {

namespace {

constexpr const char* TAG = "BOARD";

constexpr gpio_num_t kLedGpio = static_cast<gpio_num_t>(CONFIG_ATOM_LED_GPIO);
constexpr gpio_num_t kButtonGpio = static_cast<gpio_num_t>(CONFIG_ATOM_BUTTON_GPIO);
constexpr auto kLongPress = std::chrono::milliseconds(CONFIG_ATOM_BUTTON_LONG_PRESS_MS);
constexpr auto kDebounce = std::chrono::milliseconds(30);

led_strip_handle_t g_strip = nullptr;
ButtonCallback g_button_cb = nullptr;
QueueHandle_t g_button_evt_q = nullptr;
TaskHandle_t g_button_task = nullptr;
std::atomic<bool> g_initialized = false;

struct ButtonEdge {
    int64_t timestamp_us;
    int level;
};

void IRAM_ATTR button_isr(void* /*arg*/) {
    ButtonEdge e{
        .timestamp_us = esp_timer_get_time(),
        .level = gpio_get_level(kButtonGpio),
    };
    BaseType_t high_task_wakeup = pdFALSE;
    xQueueSendFromISR(g_button_evt_q, &e, &high_task_wakeup);
    if (high_task_wakeup == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

std_compat::expected<void, esp_err_t> init_led() {
    led_strip_config_t strip_cfg{};
    strip_cfg.strip_gpio_num = kLedGpio;
    strip_cfg.max_leds = 1;
    strip_cfg.led_model = LED_MODEL_WS2812;
    strip_cfg.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
    strip_cfg.flags.invert_out = false;

    led_strip_rmt_config_t rmt_cfg{};
    rmt_cfg.clk_src = RMT_CLK_SRC_DEFAULT;
    rmt_cfg.resolution_hz = 10 * 1000 * 1000;
    rmt_cfg.mem_block_symbols = 0;
    rmt_cfg.flags.with_dma = false;

    if (auto err = led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &g_strip); err != ESP_OK) {
        ESP_LOGE(TAG, "led_strip_new_rmt_device failed: %d", err);
        return std_compat::unexpected(err);
    }
    if (auto err = led_strip_clear(g_strip); err != ESP_OK) {
        return std_compat::unexpected(err);
    }
    return {};
}

} // namespace

void Board::button_task(void* /*arg*/) {
    enum class State { Idle, Pressed };
    State state = State::Idle;
    int64_t press_start = 0;
    int64_t last_edge = 0;
    bool long_fired = false;

    for (;;) {
        ButtonEdge e{};
        TickType_t timeout = (state == State::Pressed) ? pdMS_TO_TICKS(50) : portMAX_DELAY;
        if (xQueueReceive(g_button_evt_q, &e, timeout) == pdTRUE) {
            if (e.timestamp_us - last_edge < static_cast<int64_t>(kDebounce.count()) * 1000) {
                continue;
            }
            last_edge = e.timestamp_us;

            if (state == State::Idle && e.level == 0) {
                state = State::Pressed;
                press_start = e.timestamp_us;
                long_fired = false;
            } else if (state == State::Pressed && e.level == 1) {
                state = State::Idle;
                if (!long_fired && g_button_cb) {
                    g_button_cb(ButtonEvent::ShortPress);
                }
            }
        } else if (state == State::Pressed && !long_fired) {
            int64_t held_us = esp_timer_get_time() - press_start;
            if (held_us >= static_cast<int64_t>(kLongPress.count()) * 1000) {
                long_fired = true;
                if (g_button_cb) {
                    g_button_cb(ButtonEvent::LongPress);
                }
            }
        }
    }
}

std_compat::expected<Board*, esp_err_t> Board::instance() {
    static Board s_board;
    if (g_initialized.load(std::memory_order_acquire)) {
        return &s_board;
    }
    if (auto r = s_board.init(); !r) {
        return std_compat::unexpected(r.error());
    }
    g_initialized.store(true, std::memory_order_release);
    return &s_board;
}

std_compat::expected<void, esp_err_t> Board::init() {
    if (auto r = init_led(); !r) {
        return r;
    }

    g_button_evt_q = xQueueCreate(8, sizeof(ButtonEdge));
    if (g_button_evt_q == nullptr) {
        return std_compat::unexpected(ESP_ERR_NO_MEM);
    }

    gpio_config_t io{};
    io.pin_bit_mask = 1ULL << kButtonGpio;
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_ANYEDGE;
    if (auto err = gpio_config(&io); err != ESP_OK) {
        return std_compat::unexpected(err);
    }
    if (auto err = gpio_install_isr_service(0); err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return std_compat::unexpected(err);
    }
    if (auto err = gpio_isr_handler_add(kButtonGpio, button_isr, nullptr); err != ESP_OK) {
        return std_compat::unexpected(err);
    }

    if (xTaskCreate(&Board::button_task, "atom_button", 3072, nullptr, 5, &g_button_task) != pdPASS) {
        return std_compat::unexpected(ESP_ERR_NO_MEM);
    }
    return {};
}

std_compat::expected<void, esp_err_t> Board::set_led(LedColor color) {
    if (g_strip == nullptr) {
        return std_compat::unexpected(ESP_ERR_INVALID_STATE);
    }
    const uint32_t raw = static_cast<uint32_t>(color);
    const uint8_t r = (raw >> 16) & 0xFF;
    const uint8_t g = (raw >> 8) & 0xFF;
    const uint8_t b = raw & 0xFF;
    if (auto err = led_strip_set_pixel(g_strip, 0, r, g, b); err != ESP_OK) {
        return std_compat::unexpected(err);
    }
    if (auto err = led_strip_refresh(g_strip); err != ESP_OK) {
        return std_compat::unexpected(err);
    }
    return {};
}

std_compat::expected<void, esp_err_t> Board::blink_once(LedColor color, std::chrono::milliseconds duration) {
    if (auto r = set_led(color); !r) {
        return r;
    }
    vTaskDelay(pdMS_TO_TICKS(duration.count()));
    return set_led(LedColor::Off);
}

void Board::set_button_callback(ButtonCallback cb) {
    g_button_cb = std::move(cb);
}

bool Board::is_button_pressed() const {
    return gpio_get_level(kButtonGpio) == 0; // active-low (internal pull-up)
}

} // namespace atom
