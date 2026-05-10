cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS
    $ENV{IDF_PATH}/examples/bluetooth/esp_ble_mesh/common_components/example_init)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(atom_ble_mesh)
