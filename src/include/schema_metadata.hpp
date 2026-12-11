#pragma once

#include "duckdb/common/string.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/connection.hpp"

namespace duckdb {

//! Ensures `<catalog>._duck_schema` schema and `<catalog>._duck_schema.table_versions` metadata table exist
//! within an already-open connection/transaction.
void EnsureMetadataInitialized(Connection &conn, const string &catalog);

//! Returns true if `<catalog>._duck_schema.table_versions` exists.
bool HasMetadataTable(ClientContext &context, const string &catalog);

//! Replaces `{CATALOG}` placeholders in a metadata SQL template with the quoted catalog identifier.
string QualifyMetadataSQL(const char *sql_template, const string &catalog);

} // namespace duckdb
