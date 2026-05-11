cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/../components
    $ENV{IDF_PATH}/examples/bluetooth/esp_ble_mesh/common_components/example_init)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Trim the build so unused sibling components (e.g. stack_chat, which targets
# NimBLE and would conflict with the Bluedroid host this project uses) are
# excluded from compilation.
idf_build_set_property(MINIMAL_BUILD ON)

project(atom_ble_mesh)
