#include "schema_metadata.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "embedded_sql.hpp"

namespace duckdb {

string QualifyMetadataSQL(const char *sql_template, const string &catalog) {
	return StringUtil::Replace(sql_template, "{CATALOG}", KeywordHelper::WriteQuoted(catalog, '"'));
}

void EnsureMetadataInitialized(Connection &conn, const string &catalog) {
	auto res = conn.Query(QualifyMetadataSQL(sql::EXTENSION_SCHEMA, catalog));
	if (res->HasError()) {
		throw InvalidInputException("duck_schema metadata initialization failed: %s", res->GetError());
	}
}

bool HasMetadataTable(Connection &conn, const string &catalog) {
	auto stmt = conn.Prepare(sql::HAS_METADATA_TABLE);
	if (stmt->HasError()) {
		throw InvalidInputException("Failed to check duck_schema metadata existence: %s", stmt->GetError());
	}
	vector<Value> params {Value(catalog)};
	auto res = stmt->Execute(params);
	if (res->HasError()) {
		throw InvalidInputException("Failed to check duck_schema metadata existence: %s", res->GetError());
	}
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return true;
		}
	}
	return false;
}

} // namespace duckdb
