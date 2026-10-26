# This file is included by DuckDB's build system. It specifies which extension to load

# Extension from this repo
duckdb_extension_load(schema_management
    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}
)
duckdb_extension_statically_link(schema_management)

# Any extra extensions that should be built
# e.g.: duckdb_extension_load(json)
