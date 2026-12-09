#pragma once

#include "duckdb/main/connection.hpp"

namespace duckdb {

//! Ensures `_duck_schema` schema and `_duck_schema.table_versions` metadata table exist
//! within an already-open connection/transaction.
void EnsureMetadataInitialized(Connection &conn);

} // namespace duckdb
