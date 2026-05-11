# Header-only shim of C++23 std utilities that are not yet available on older
# ESP-IDF / GCC toolchains. Currently provides std_compat::expected / std_compat::unexpected.
idf_component_register(INCLUDE_DIRS ".")
