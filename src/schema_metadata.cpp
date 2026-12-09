#include "schema_metadata.hpp"

#include "duckdb/common/exception.hpp"
#include "embedded_sql.hpp"

namespace duckdb {

void EnsureMetadataInitialized(Connection &conn) {
	auto res = conn.Query(sql::EXTENSION_SCHEMA);
	if (res->HasError()) {
		throw InvalidInputException("duck_schema metadata initialization failed: %s", res->GetError());
	}
}

} // namespace duckdb
