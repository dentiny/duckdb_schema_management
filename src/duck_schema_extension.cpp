#define DUCKDB_EXTENSION_MAIN

#include "duck_schema_extension.hpp"
#include "schema_metadata.hpp"

#include "duckdb.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/function/table_function.hpp"

namespace duckdb {

namespace {

struct DuckSchemaInitState : public GlobalTableFunctionState {
	bool done = false;
};

unique_ptr<FunctionData> DuckSchemaInitBind(ClientContext &context, TableFunctionBindInput &input,
                                            vector<LogicalType> &return_types, vector<Identifier> &names) {
	names.emplace_back("metadata_schema");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("metadata_table");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("status");
	return_types.emplace_back(LogicalType::VARCHAR);

	return nullptr;
}

unique_ptr<GlobalTableFunctionState> DuckSchemaInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
	return make_uniq<DuckSchemaInitState>();
}

void DuckSchemaInitExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<DuckSchemaInitState>();
	if (state.done) {
		output.SetCardinality(0);
		return;
	}

	EnsureMetadataInitialized(context);

	output.SetValue(0, 0, Value(DUCK_SCHEMA_METADATA_SCHEMA));
	output.SetValue(1, 0, Value(DUCK_SCHEMA_VERSIONS_TABLE));
	output.SetValue(2, 0, Value("INITIALIZED"));
	output.SetCardinality(1);
	state.done = true;
}

} // namespace

static void LoadInternal(ExtensionLoader &loader) {
	loader.SetDescription("Schema evolution management for DuckDB");

	TableFunction init_func("duck_schema_init", {}, DuckSchemaInitExecute, DuckSchemaInitBind, DuckSchemaInitGlobal);
	loader.RegisterFunction(init_func);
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
