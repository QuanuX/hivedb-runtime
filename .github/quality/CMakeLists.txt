# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.31)
project(HiveDBInstalledConsumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
find_package(HiveDBRuntime 0.2.0 EXACT CONFIG REQUIRED)
add_executable(consume consumer.cpp)
target_link_libraries(consume PRIVATE HiveDB::runtime)
enable_testing()
add_test(NAME installed_consumer COMMAND consume)
if(UNIX)
  add_library(probe_fixture MODULE probe.cpp)
  target_link_libraries(probe_fixture PRIVATE HiveDB::plugin_api)
  set_target_properties(probe_fixture PROPERTIES PREFIX "")
  add_test(NAME research_path_boundaries COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/research.sh"
           "$<TARGET_FILE_DIR:HiveDB::hivedb>/../bin/hive"
           "$<TARGET_FILE_DIR:HiveDB::runtime>/../bin"
           "$<TARGET_FILE:probe_fixture>" "${CMAKE_SHARED_MODULE_SUFFIX}")
  set_tests_properties(research_path_boundaries PROPERTIES TIMEOUT 30)
endif()
