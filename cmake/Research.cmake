# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
set(HIVEDB_RESEARCH_MODULE_DIR "" CACHE PATH
    "Additional trusted absolute directory containing the research CLI's native modules")
if(HIVEDB_RESEARCH_MODULE_DIR AND NOT IS_ABSOLUTE "${HIVEDB_RESEARCH_MODULE_DIR}")
    message(FATAL_ERROR "Use an absolute trusted HiveDB research module directory")
endif()
foreach(tool IN ITEMS explain analogues doctor)
    add_executable(hive-${tool} tools/${tool}.cpp)
    target_compile_definitions(hive-${tool} PRIVATE
        HIVEDB_RESEARCH_MODULE_DIR="${HIVEDB_RESEARCH_MODULE_DIR}"
        HIVEDB_RESEARCH_MODULE_SUFFIX="${CMAKE_SHARED_MODULE_SUFFIX}")
    target_link_libraries(hive-${tool} PRIVATE HiveDB::runtime)
    target_include_directories(hive-${tool} PRIVATE third_party/blake3)
    install(TARGETS hive-${tool} RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endforeach()
install(FILES RESEARCH.md ANALOGUES.md DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/HiveDBRuntime")
if(BUILD_TESTING AND UNIX AND TARGET hive AND NOT HIVEDB_READER_ONLY
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/research.sh")
    add_test(NAME research COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/research.sh"
        "$<TARGET_FILE:hive>" "$<TARGET_FILE:hive-explain>" "$<TARGET_FILE:hive-doctor>"
        "$<TARGET_FILE:hivedb_indexed>" "$<TARGET_FILE:hivedb_ohlc>" "$<TARGET_FILE:hivedb_geometry>"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/draft-01.hive")
    add_test(NAME analogues COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/analogues.sh"
        "$<TARGET_FILE:hive-analogues>" "$<TARGET_FILE:hive>")
endif()
