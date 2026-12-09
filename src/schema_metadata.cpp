#include "schema_metadata.hpp"

#include "duckdb/common/exception.hpp"
#include "extension_schema_sql.hpp"

namespace duckdb {

void EnsureMetadataInitialized(Connection &conn) {
	auto res = conn.Query(EXTENSION_SCHEMA_SQL);
	if (res->HasError()) {
		throw InvalidInputException("duck_schema metadata initialization failed: %s", res->GetError());
	}
}

} // namespace duckdb
