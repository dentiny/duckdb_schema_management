cmake_minimum_required(VERSION 3.5)

set(TARGET_NAME schema_management)

set(EXTENSION_NAME ${TARGET_NAME}_extension)
set(LOADABLE_EXTENSION_NAME ${TARGET_NAME}_loadable_extension)

project(${TARGET_NAME})

set(CMAKE_CXX_STANDARD
    "17"
    CACHE STRING "C++ standard to enforce")
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(src/include)

set(EXTENSION_SOURCES src/schema_management_extension.cpp)

build_static_extension(${TARGET_NAME} ${EXTENSION_SOURCES})
build_loadable_extension(${TARGET_NAME} " " ${EXTENSION_SOURCES})

if(BUILD_UNITTESTS AND NOT BUILD_EXTENSIONS_ONLY)
  add_executable(schema_management_api_tests test/cpp/test_atomic_prepare.cpp)
  target_include_directories(schema_management_api_tests
                             PRIVATE ${CMAKE_SOURCE_DIR}/third_party/catch)
  target_link_libraries(schema_management_api_tests PRIVATE duckdb)
endif()

install(
  TARGETS ${EXTENSION_NAME}
  EXPORT "${DUCKDB_EXPORT_SET}"
  LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
  ARCHIVE DESTINATION "${INSTALL_LIB_DIR}")
