# Header-only shim of C++23 std utilities that are not yet available on older
# ESP-IDF / GCC toolchains. Currently provides atom::expected / atom::unexpected.
idf_component_register(INCLUDE_DIRS ".")
