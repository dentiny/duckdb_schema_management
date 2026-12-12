#include "schema_functions.hpp"

#include "duckdb/common/constants.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/file_system.hpp"
#include "duckdb/function/function_set.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/main/database_manager.hpp"
#include "schema_manager.hpp"

namespace duckdb {

namespace {

string ExtractRequiredString(const Value &val, const char *param_name) {
	if (val.IsNull()) {
		throw InvalidInputException("%s cannot be NULL", param_name);
	}
	return val.GetValue<string>();
}

string CurrentCatalogName(ClientContext &context) {
	return DatabaseManager::GetDefaultDatabase(context).GetIdentifierName();
}

string ExtractCatalogNamedParam(ClientContext &context, const named_argument_map_t &named_parameters) {
	auto it = named_parameters.find("catalog_name");
	if (it == named_parameters.end() || it->second.IsNull()) {
		return CurrentCatalogName(context);
	}
	return it->second.GetValue<string>();
}

string ExtractSchemaNamedParam(const named_argument_map_t &named_parameters) {
	auto it = named_parameters.find("schema_name");
	if (it == named_parameters.end()) {
		return DEFAULT_SCHEMA;
	}
	return ExtractRequiredString(it->second, "schema_name");
}

TableIdentifier ExtractTargetIdentifier(ClientContext &context, const TableFunctionBindInput &input) {
	return {ExtractCatalogNamedParam(context, input.named_parameters),
	        ExtractSchemaNamedParam(input.named_parameters),
	        ExtractRequiredString(input.inputs[0], "table_name")};
}

Value ExtractOptionalVarcharParam(const named_argument_map_t &named_parameters, const char *param_name) {
	auto it = named_parameters.find(param_name);
	return it != named_parameters.end() ? it->second : Value(LogicalType::VARCHAR);
}

string ReadSQLFile(ClientContext &context, const string &path) {
	auto &fs = FileSystem::GetFileSystem(context);
	auto handle = fs.OpenFile(path, FileFlags::FILE_FLAGS_READ);
	const auto file_size = handle->GetFileSize();
	string content(file_size, '\0');
	idx_t total_read = 0;
	while (total_read < file_size) {
		auto bytes_read = handle->Read(&content[total_read], file_size - total_read);
		if (bytes_read <= 0) {
			break;
		}
		total_read += static_cast<idx_t>(bytes_read);
	}
	content.resize(total_read);
	return content;
}

void ResolveSQLInput(ClientContext &context, const Value &inline_sql, const Value &file_path, const char *sql_param,
                     const char *file_param, string &out_sql, Value &out_source) {
	const bool has_sql = !inline_sql.IsNull();
	const bool has_file = !file_path.IsNull();
	if (has_sql == has_file) {
		throw InvalidInputException("Specify exactly one of %s or %s", sql_param, file_param);
	}
	if (has_file) {
		const string path = file_path.GetValue<string>();
		out_sql = ReadSQLFile(context, path);
		out_source = file_path;
	} else {
		out_sql = inline_sql.GetValue<string>();
		out_source = Value(LogicalType::VARCHAR);
	}
}

struct EvolveBindData : public TableFunctionData {
	bool is_replay = false;
	EvolveRequest evolve;
	ReplayRequest replay;
};

struct SingleRowState : public GlobalTableFunctionState {
	bool done = false;
};

void AddEvolveOutputColumns(vector<LogicalType> &return_types, vector<Identifier> &names) {
	names.emplace_back("target_catalog");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_schema");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_table");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("previous_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("new_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("status");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("table_definition");
	return_types.emplace_back(LogicalType::VARCHAR);
}

void WriteEvolveResult(const EvolveResult &res, DataChunk &output) {
	output.SetValue(0, 0, Value(res.target.catalog));
	output.SetValue(1, 0, Value(res.target.schema));
	output.SetValue(2, 0, Value(res.target.table));
	output.SetValue(3, 0, Value::BIGINT(res.previous_version));
	output.SetValue(4, 0, Value::BIGINT(res.new_version));
	output.SetValue(5, 0, Value(res.status));
	output.SetValue(6, 0, res.table_definition);
	output.SetCardinality(1);
}

unique_ptr<FunctionData> EvolveInlineBind(ClientContext &context, TableFunctionBindInput &input,
                                          vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	bind_data->evolve.target = ExtractTargetIdentifier(context, input);
	bind_data->evolve.roll_forward_sql = ExtractRequiredString(input.inputs[1], "roll_forward_sql");
	bind_data->evolve.rollback_sql = ExtractRequiredString(input.inputs[2], "rollback_sql");
	bind_data->evolve.description = ExtractOptionalVarcharParam(input.named_parameters, "description");
	AddEvolveOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<FunctionData> EvolveFileBind(ClientContext &context, TableFunctionBindInput &input,
                                        vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	bind_data->evolve.target = ExtractTargetIdentifier(context, input);
	const string up_path = ExtractRequiredString(input.inputs[1], "roll_forward_file");
	const string down_path = ExtractRequiredString(input.inputs[2], "rollback_file");
	bind_data->evolve.roll_forward_sql = ReadSQLFile(context, up_path);
	bind_data->evolve.rollback_sql = ReadSQLFile(context, down_path);
	bind_data->evolve.roll_forward_source = Value(up_path);
	bind_data->evolve.rollback_source = Value(down_path);
	bind_data->evolve.description = ExtractOptionalVarcharParam(input.named_parameters, "description");
	AddEvolveOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<FunctionData> EvolveSingleArgBind(ClientContext &context, TableFunctionBindInput &input,
                                             vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	TableIdentifier target = ExtractTargetIdentifier(context, input);

	Value up_sql = ExtractOptionalVarcharParam(input.named_parameters, "roll_forward_sql");
	Value up_file = ExtractOptionalVarcharParam(input.named_parameters, "roll_forward_file");
	Value down_sql = ExtractOptionalVarcharParam(input.named_parameters, "rollback_sql");
	Value down_file = ExtractOptionalVarcharParam(input.named_parameters, "rollback_file");

	if (up_sql.IsNull() && up_file.IsNull() && down_sql.IsNull() && down_file.IsNull()) {
		bind_data->is_replay = true;
		bind_data->replay.target = std::move(target);
	} else {
		bind_data->evolve.target = std::move(target);
		ResolveSQLInput(context, up_sql, up_file, "roll_forward_sql", "roll_forward_file",
		                bind_data->evolve.roll_forward_sql, bind_data->evolve.roll_forward_source);
		ResolveSQLInput(context, down_sql, down_file, "rollback_sql", "rollback_file", bind_data->evolve.rollback_sql,
		                bind_data->evolve.rollback_source);
		bind_data->evolve.description = ExtractOptionalVarcharParam(input.named_parameters, "description");
	}
	AddEvolveOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<FunctionData> ReplayTargetBind(ClientContext &context, TableFunctionBindInput &input,
                                          vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	bind_data->is_replay = true;
	bind_data->replay.target = ExtractTargetIdentifier(context, input);
	if (input.inputs[1].IsNull()) {
		throw InvalidInputException("target_version cannot be NULL");
	}
	bind_data->replay.has_target_version = true;
	bind_data->replay.target_version = input.inputs[1].GetValue<int64_t>();
	AddEvolveOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<GlobalTableFunctionState> SingleRowInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
	return make_uniq<SingleRowState>();
}

void EvolveExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<SingleRowState>();
	if (state.done) {
		output.SetCardinality(0);
		return;
	}

	const auto &bind_data = data.bind_data->Cast<EvolveBindData>();
	auto res = bind_data.is_replay ? SchemaManager::ReplayToVersion(context, bind_data.replay)
	                               : SchemaManager::EvolveForwardOne(context, bind_data.evolve);
	WriteEvolveResult(res, output);
	state.done = true;
}

struct RollbackBindData : public TableFunctionData {
	RollbackRequest request;
};

unique_ptr<FunctionData> RollbackBind(ClientContext &context, TableFunctionBindInput &input,
                                      vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<RollbackBindData>();
	bind_data->request.target = ExtractTargetIdentifier(context, input);
	if (input.inputs.size() >= 2) {
		if (input.inputs[1].IsNull()) {
			throw InvalidInputException("steps cannot be NULL");
		}
		bind_data->request.steps = input.inputs[1].GetValue<int64_t>();
	}

	names.emplace_back("target_catalog");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_schema");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_table");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("from_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("to_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("rolled_back_count");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("table_definition");
	return_types.emplace_back(LogicalType::VARCHAR);

	return std::move(bind_data);
}

void RollbackExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<SingleRowState>();
	if (state.done) {
		output.SetCardinality(0);
		return;
	}

	const auto &bind_data = data.bind_data->Cast<RollbackBindData>();
	auto res = SchemaManager::RollbackN(context, bind_data.request);

	output.SetValue(0, 0, Value(res.target.catalog));
	output.SetValue(1, 0, Value(res.target.schema));
	output.SetValue(2, 0, Value(res.target.table));
	output.SetValue(3, 0, Value::BIGINT(res.from_version));
	output.SetValue(4, 0, Value::BIGINT(res.to_version));
	output.SetValue(5, 0, Value::BIGINT(res.rolled_back_count));
	output.SetValue(6, 0, res.table_definition);
	output.SetCardinality(1);
	state.done = true;
}

struct VersionBindData : public TableFunctionData {
	bool single_table = false;
	TableIdentifier target;
	string catalog;
	Value schema_filter = Value(LogicalType::VARCHAR);
};

struct VersionQueryState : public GlobalTableFunctionState {
	bool fetched = false;
	vector<TableVersionInfo> rows;
	idx_t offset = 0;
};

void AddVersionOutputColumns(vector<LogicalType> &return_types, vector<Identifier> &names) {
	names.emplace_back("target_catalog");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_schema");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_table");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("current_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("latest_stored_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("table_definition");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("description");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("applied_at");
	return_types.emplace_back(LogicalType::TIMESTAMP);
}

unique_ptr<FunctionData> VersionSingleBind(ClientContext &context, TableFunctionBindInput &input,
                                           vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<VersionBindData>();
	bind_data->single_table = true;
	bind_data->target = ExtractTargetIdentifier(context, input);
	AddVersionOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<FunctionData> VersionListBind(ClientContext &context, TableFunctionBindInput &input,
                                         vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<VersionBindData>();
	bind_data->single_table = false;
	bind_data->catalog = ExtractCatalogNamedParam(context, input.named_parameters);
	bind_data->schema_filter = ExtractOptionalVarcharParam(input.named_parameters, "schema_name");
	AddVersionOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<GlobalTableFunctionState> VersionInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
	return make_uniq<VersionQueryState>();
}

void VersionExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<VersionQueryState>();
	const auto &bind_data = data.bind_data->Cast<VersionBindData>();

	if (!state.fetched) {
		if (bind_data.single_table) {
			state.rows.push_back(SchemaManager::GetTableVersion(context, bind_data.target));
		} else {
			state.rows = SchemaManager::ListTableVersions(context, bind_data.catalog, bind_data.schema_filter);
		}
		state.fetched = true;
	}

	if (state.offset >= state.rows.size()) {
		output.SetCardinality(0);
		return;
	}

	const idx_t count = MinValue<idx_t>(STANDARD_VECTOR_SIZE, state.rows.size() - state.offset);
	for (idx_t i = 0; i < count; i++) {
		const auto &row = state.rows[state.offset + i];
		output.SetValue(0, i, Value(row.target.catalog));
		output.SetValue(1, i, Value(row.target.schema));
		output.SetValue(2, i, Value(row.target.table));
		output.SetValue(3, i, Value::BIGINT(row.current_version));
		output.SetValue(4, i, Value::BIGINT(row.latest_stored_version));
		output.SetValue(5, i, row.table_definition);
		output.SetValue(6, i, row.description);
		output.SetValue(7, i, row.applied_at);
	}
	state.offset += count;
	output.SetCardinality(count);
}

} // namespace

void RegisterSchemaFunctions(ExtensionLoader &loader) {
	TableFunctionSet evolve_set("duck_schema_evolve");
	TableFunction evolve_inline({LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::VARCHAR}, EvolveExecute,
	                            EvolveInlineBind, SingleRowInitGlobal);
	evolve_inline.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA))
	    .AddKeywordOnly("description", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	evolve_set.AddFunction(evolve_inline);

	TableFunction evolve_single({LogicalType::VARCHAR}, EvolveExecute, EvolveSingleArgBind, SingleRowInitGlobal);
	evolve_single.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA))
	    .AddKeywordOnly("roll_forward_sql", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("roll_forward_file", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("rollback_sql", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("rollback_file", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("description", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	evolve_set.AddFunction(evolve_single);

	TableFunction replay_to({LogicalType::VARCHAR, LogicalType::BIGINT}, EvolveExecute, ReplayTargetBind,
	                        SingleRowInitGlobal);
	replay_to.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	evolve_set.AddFunction(replay_to);
	loader.RegisterFunction(evolve_set);

	TableFunction evolve_file("duck_schema_evolve_file",
	                          {LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::VARCHAR}, EvolveExecute,
	                          EvolveFileBind, SingleRowInitGlobal);
	evolve_file.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA))
	    .AddKeywordOnly("description", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	loader.RegisterFunction(evolve_file);

	TableFunctionSet rollback_set("duck_schema_rollback");
	TableFunction rollback_one({LogicalType::VARCHAR}, RollbackExecute, RollbackBind, SingleRowInitGlobal);
	rollback_one.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	rollback_set.AddFunction(rollback_one);

	TableFunction rollback_n({LogicalType::VARCHAR, LogicalType::BIGINT}, RollbackExecute, RollbackBind,
	                         SingleRowInitGlobal);
	rollback_n.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	rollback_set.AddFunction(rollback_n);
	loader.RegisterFunction(rollback_set);

	TableFunctionSet version_set("duck_schema_version");
	TableFunction version_single({LogicalType::VARCHAR}, VersionExecute, VersionSingleBind, VersionInitGlobal);
	version_single.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	version_set.AddFunction(version_single);

	TableFunction version_all({}, VersionExecute, VersionListBind, VersionInitGlobal);
	version_all.GetSignature()
	    .AddKeywordOnly("catalog_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR))
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	version_set.AddFunction(version_all);
	loader.RegisterFunction(version_set);
}

} // namespace duckdb
