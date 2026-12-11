#include "schema_metadata.hpp"

#include "duckdb/catalog/catalog.hpp"
#include "duckdb/catalog/catalog_entry/table_catalog_entry.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "duckdb/parser/qualified_name.hpp"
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

bool HasMetadataTable(ClientContext &context, const string &catalog) {
	auto entry = Catalog::GetEntry<TableCatalogEntry>(
	    context, QualifiedName(Identifier(catalog), Identifier("_duck_schema"), Identifier("table_versions")),
	    OnEntryNotFound::RETURN_NULL);
	return entry != nullptr;
}

} // namespace duckdb
