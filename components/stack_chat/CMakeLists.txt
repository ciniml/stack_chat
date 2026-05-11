idf_component_register(
    SRCS
        "src/ble_adv.cpp"
        "src/node_id.cpp"
        "src/peer_table.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES
        bt
        nvs_flash
        esp_timer
        esp_system
        esp_hw_support)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-missing-field-initializers -fno-exceptions -fno-rtti>)
