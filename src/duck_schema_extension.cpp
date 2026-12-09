#define DUCKDB_EXTENSION_MAIN

#include "duck_schema_extension.hpp"
#include "schema_functions.hpp"

#include "duckdb.hpp"

namespace duckdb {

static void LoadInternal(ExtensionLoader &loader) {
	loader.SetDescription("Schema evolution management for DuckDB");
	RegisterSchemaFunctions(loader);
}

void DuckSchemaExtension::Load(ExtensionLoader &loader) {
	LoadInternal(loader);
}

std::string DuckSchemaExtension::Name() {
	return "duck_schema";
}

std::string DuckSchemaExtension::Version() const {
#ifdef EXT_VERSION_DUCK_SCHEMA
	return EXT_VERSION_DUCK_SCHEMA;
#else
	return "";
#endif
}

} // namespace duckdb

extern "C" {

DUCKDB_CPP_EXTENSION_ENTRY(duck_schema, loader) {
	duckdb::LoadInternal(loader);
}
}
