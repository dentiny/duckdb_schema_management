#pragma once

#include "duckdb/main/client_context.hpp"
#include "duckdb/main/connection.hpp"

namespace duckdb {

constexpr const char *DUCK_SCHEMA_METADATA_SCHEMA = "_duck_schema";
constexpr const char *DUCK_SCHEMA_VERSIONS_TABLE = "table_versions";

//! Ensures `_duck_schema` schema and `_duck_schema.table_versions` metadata table exist.
//! Throws if called inside an explicit transaction.
void EnsureMetadataInitialized(ClientContext &context);

//! Ensures metadata schema and table exist within an already-open connection/transaction.
void EnsureMetadataInitialized(Connection &conn);

} // namespace duckdb
