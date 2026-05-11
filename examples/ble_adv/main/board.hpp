#pragma once

#include <chrono>
#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "expected.hpp"

namespace atom {

enum class LedColor : uint32_t {
    Off = 0x000000,
    Red = 0x200000,
    Green = 0x002000,
    Blue = 0x000020,
    White = 0x202020,
    Yellow = 0x202000,
};

enum class ButtonEvent {
    ShortPress,
    LongPress,
};

using ButtonCallback = std::function<void(ButtonEvent)>;

class Board {
public:
    static std_compat::expected<Board*, esp_err_t> instance();

    std_compat::expected<void, esp_err_t> set_led(LedColor color);
    std_compat::expected<void, esp_err_t> blink_once(LedColor color, std::chrono::milliseconds duration);

    void set_button_callback(ButtonCallback cb);

    // True iff the button is currently being held down. Useful for
    // boot-time recovery gestures (read it before any debounce delay).
    bool is_button_pressed() const;

    Board(const Board&) = delete;
    Board& operator=(const Board&) = delete;

private:
    Board() = default;
    std_compat::expected<void, esp_err_t> init();

    static void button_task(void* arg);
};

} // namespace atom
