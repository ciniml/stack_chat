cmake_minimum_required(VERSION 3.22)

# Pull in shared components living at the repository root (../components/...).
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../components)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(atom_ble_adv)
