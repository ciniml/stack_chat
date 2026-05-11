set(srcs
    "main.cpp"
    "board.cpp"
    "node_id.cpp"
    "peer_table.cpp"
    "ble_adv.cpp")

idf_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        bt
        driver
        esp_driver_gpio
        esp_driver_rmt
        led_strip)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_23)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-missing-field-initializers -fno-exceptions -fno-rtti>)
