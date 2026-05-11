cmake_minimum_required(VERSION 3.22)

# Discover the in-tree stack_chat component shipped alongside this example
# (../../components/stack_chat/). When the example is fetched from the ESP
# Component Registry instead, the consumer's project pulls stack_chat from
# the registry directly and this EXTRA_COMPONENT_DIRS entry is harmless even
# if the path doesn't exist.
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../components)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(atom_ble_adv)
