cmake_minimum_required(VERSION 3.5)

# Set extension name here
set(TARGET_NAME duck_schema)

set(EXTENSION_NAME ${TARGET_NAME}_extension)
set(LOADABLE_EXTENSION_NAME ${TARGET_NAME}_loadable_extension)

project(${TARGET_NAME})

set(CMAKE_CXX_STANDARD
    "17"
    CACHE STRING "C++ standard to enforce")
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Embed sql/extension_schema.sql into a generated header at configure time
set(EXTENSION_SCHEMA_SQL_FILE "${CMAKE_CURRENT_SOURCE_DIR}/sql/extension_schema.sql")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${EXTENSION_SCHEMA_SQL_FILE}")
file(READ "${EXTENSION_SCHEMA_SQL_FILE}" EXTENSION_SCHEMA_SQL_CONTENT)
set(GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/extension_schema_sql.hpp.in"
  "${GENERATED_INCLUDE_DIR}/extension_schema_sql.hpp"
  @ONLY)

include_directories(src/include "${GENERATED_INCLUDE_DIR}")

set(EXTENSION_SOURCES
    src/duck_schema_extension.cpp
    src/schema_metadata.cpp
    src/schema_manager.cpp
    src/schema_functions.cpp)

build_static_extension(${TARGET_NAME} ${EXTENSION_SOURCES})
build_loadable_extension(${TARGET_NAME} " " ${EXTENSION_SOURCES})

install(
  TARGETS ${EXTENSION_NAME}
  EXPORT "${DUCKDB_EXPORT_SET}"
  LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
  ARCHIVE DESTINATION "${INSTALL_LIB_DIR}")
