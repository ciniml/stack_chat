cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/../components
    $ENV{IDF_PATH}/examples/bluetooth/esp_ble_mesh/common_components/example_init)

# Trim the build so unused sibling components (e.g. stack_chat, which targets
# NimBLE and would conflict with the Bluedroid host this project uses) are
# excluded from compilation. ESP-IDF 6.0 has idf_build_set_property(MINIMAL_BUILD
# ON), but 5.x predates that — the portable way is to set COMPONENTS to "main"
# before project.cmake is included so the component manager only walks main's
# REQUIRES graph.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(atom_ble_mesh)
