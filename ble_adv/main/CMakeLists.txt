set(srcs
    "main.cpp"
    "board.cpp")

idf_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "."
    REQUIRES
        atom_compat
        nvs_flash
        driver
        esp_driver_gpio
        esp_driver_rmt
        esp_timer
        led_strip
        stack_chat)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-missing-field-initializers -fno-exceptions -fno-rtti>)
