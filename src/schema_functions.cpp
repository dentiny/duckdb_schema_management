#include "schema_functions.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/function/function_set.hpp"
#include "duckdb/function/table_function.hpp"
#include "schema_manager.hpp"

namespace duckdb {

namespace {

constexpr const char *DEFAULT_TARGET_SCHEMA = "main";

string ExtractRequiredString(const Value &val, const char *param_name) {
	if (val.IsNull()) {
		throw InvalidInputException("%s cannot be NULL", param_name);
	}
	return val.GetValue<string>();
}

string ExtractSchemaNamedParam(const named_argument_map_t &named_parameters) {
	for (const auto &kv : named_parameters) {
		if (StringUtil::Lower(kv.first) == "schema_name") {
			if (kv.second.IsNull()) {
				throw InvalidInputException("schema_name cannot be NULL");
			}
			return kv.second.GetValue<string>();
		}
	}
	return DEFAULT_TARGET_SCHEMA;
}

Value ExtractOptionalVarcharParam(const named_argument_map_t &named_parameters, const char *param_name) {
	for (const auto &kv : named_parameters) {
		if (StringUtil::Lower(kv.first) == param_name) {
			return kv.second;
		}
	}
	return Value(LogicalType::VARCHAR);
}

//===--------------------------------------------------------------------===//
// duck_schema_evolve
//===--------------------------------------------------------------------===//

struct EvolveBindData : public TableFunctionData {
	string target_schema;
	string target_table;
	string roll_forward_sql;
	string rollback_sql;
	Value description;

	unique_ptr<FunctionData> Copy() const override {
		auto copy = make_uniq<EvolveBindData>();
		copy->target_schema = target_schema;
		copy->target_table = target_table;
		copy->roll_forward_sql = roll_forward_sql;
		copy->rollback_sql = rollback_sql;
		copy->description = description;
		return std::move(copy);
	}

	bool Equals(const FunctionData &other_p) const override {
		const auto &other = other_p.Cast<EvolveBindData>();
		return target_schema == other.target_schema && target_table == other.target_table &&
		       roll_forward_sql == other.roll_forward_sql && rollback_sql == other.rollback_sql &&
		       description == other.description;
	}
};

struct SingleRowState : public GlobalTableFunctionState {
	bool done = false;
};

unique_ptr<FunctionData> EvolveBind(ClientContext &context, TableFunctionBindInput &input,
                                    vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	bind_data->target_table = ExtractRequiredString(input.inputs[0], "table_name");
	bind_data->roll_forward_sql = ExtractRequiredString(input.inputs[1], "roll_forward_sql");
	bind_data->rollback_sql = ExtractRequiredString(input.inputs[2], "rollback_sql");
	bind_data->target_schema = ExtractSchemaNamedParam(input.named_parameters);
	bind_data->description = ExtractOptionalVarcharParam(input.named_parameters, "description");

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
	auto res = SchemaManager::EvolveForwardOne(
	    context, bind_data.target_schema, bind_data.target_table, bind_data.roll_forward_sql, bind_data.rollback_sql,
	    Value(LogicalType::VARCHAR), Value(LogicalType::VARCHAR), bind_data.description);

	output.SetValue(0, 0, Value(res.target_schema));
	output.SetValue(1, 0, Value(res.target_table));
	output.SetValue(2, 0, Value::BIGINT(res.previous_version));
	output.SetValue(3, 0, Value::BIGINT(res.new_version));
	output.SetValue(4, 0, Value(res.status));
	output.SetValue(5, 0, res.table_definition);
	output.SetCardinality(1);
	state.done = true;
}

//===--------------------------------------------------------------------===//
// duck_schema_rollback
//===--------------------------------------------------------------------===//

struct RollbackBindData : public TableFunctionData {
	string target_schema;
	string target_table;
	int64_t steps = 1;

	unique_ptr<FunctionData> Copy() const override {
		auto copy = make_uniq<RollbackBindData>();
		copy->target_schema = target_schema;
		copy->target_table = target_table;
		copy->steps = steps;
		return std::move(copy);
	}

	bool Equals(const FunctionData &other_p) const override {
		const auto &other = other_p.Cast<RollbackBindData>();
		return target_schema == other.target_schema && target_table == other.target_table && steps == other.steps;
	}
};

unique_ptr<FunctionData> RollbackBind(ClientContext &context, TableFunctionBindInput &input,
                                      vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<RollbackBindData>();
	bind_data->target_table = ExtractRequiredString(input.inputs[0], "table_name");
	if (input.inputs.size() >= 2) {
		if (input.inputs[1].IsNull()) {
			throw InvalidInputException("steps cannot be NULL");
		}
		bind_data->steps = input.inputs[1].GetValue<int64_t>();
	} else {
		bind_data->steps = 1;
	}
	bind_data->target_schema = ExtractSchemaNamedParam(input.named_parameters);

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
	auto res = SchemaManager::RollbackN(context, bind_data.target_schema, bind_data.target_table, bind_data.steps);

	output.SetValue(0, 0, Value(res.target_schema));
	output.SetValue(1, 0, Value(res.target_table));
	output.SetValue(2, 0, Value::BIGINT(res.from_version));
	output.SetValue(3, 0, Value::BIGINT(res.to_version));
	output.SetValue(4, 0, Value::BIGINT(res.rolled_back_count));
	output.SetValue(5, 0, res.table_definition);
	output.SetCardinality(1);
	state.done = true;
}

//===--------------------------------------------------------------------===//
// duck_schema_versions
//===--------------------------------------------------------------------===//

struct TableFilterBindData : public TableFunctionData {
	string target_schema;
	string target_table;
	bool filter_by_table = false;

	unique_ptr<FunctionData> Copy() const override {
		auto copy = make_uniq<TableFilterBindData>();
		copy->target_schema = target_schema;
		copy->target_table = target_table;
		copy->filter_by_table = filter_by_table;
		return std::move(copy);
	}

	bool Equals(const FunctionData &other_p) const override {
		const auto &other = other_p.Cast<TableFilterBindData>();
		return target_schema == other.target_schema && target_table == other.target_table &&
		       filter_by_table == other.filter_by_table;
	}
};

struct VersionsState : public GlobalTableFunctionState {
	vector<VersionRecord> records;
	idx_t offset = 0;
};

unique_ptr<FunctionData> VersionsBind(ClientContext &context, TableFunctionBindInput &input,
                                      vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<TableFilterBindData>();
	if (!input.inputs.empty()) {
		bind_data->filter_by_table = true;
		bind_data->target_table = ExtractRequiredString(input.inputs[0], "table_name");
		bind_data->target_schema = ExtractSchemaNamedParam(input.named_parameters);
	}

	names.emplace_back("target_schema");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_table");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("status");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("roll_forward_sql");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("rollback_sql");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("table_definition");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("description");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("applied_at");
	return_types.emplace_back(LogicalType::TIMESTAMP);

	names.emplace_back("rolled_back_at");
	return_types.emplace_back(LogicalType::TIMESTAMP);

	return std::move(bind_data);
}

unique_ptr<GlobalTableFunctionState> VersionsInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
	auto state = make_uniq<VersionsState>();
	const auto &bind_data = input.bind_data->Cast<TableFilterBindData>();
	state->records = SchemaManager::ListVersions(context, bind_data.target_schema, bind_data.target_table,
	                                             bind_data.filter_by_table);
	return std::move(state);
}

void VersionsExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<VersionsState>();
	idx_t count = 0;
	while (state.offset < state.records.size() && count < STANDARD_VECTOR_SIZE) {
		const auto &rec = state.records[state.offset];
		output.SetValue(0, count, Value(rec.target_schema));
		output.SetValue(1, count, Value(rec.target_table));
		output.SetValue(2, count, Value::BIGINT(rec.version));
		output.SetValue(3, count, Value(rec.status));
		output.SetValue(4, count, Value(rec.roll_forward_sql));
		output.SetValue(5, count, Value(rec.rollback_sql));
		output.SetValue(6, count, rec.table_definition);
		output.SetValue(7, count, rec.description);
		output.SetValue(8, count, rec.applied_at);
		output.SetValue(9, count, rec.rolled_back_at);
		state.offset++;
		count++;
	}
	output.SetCardinality(count);
}

//===--------------------------------------------------------------------===//
// duck_schema_current
//===--------------------------------------------------------------------===//

struct CurrentState : public GlobalTableFunctionState {
	vector<CurrentSchemaRecord> records;
	idx_t offset = 0;
};

unique_ptr<FunctionData> CurrentBind(ClientContext &context, TableFunctionBindInput &input,
                                     vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<TableFilterBindData>();
	if (!input.inputs.empty()) {
		bind_data->filter_by_table = true;
		bind_data->target_table = ExtractRequiredString(input.inputs[0], "table_name");
		bind_data->target_schema = ExtractSchemaNamedParam(input.named_parameters);
	}

	names.emplace_back("target_schema");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("target_table");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("current_version");
	return_types.emplace_back(LogicalType::BIGINT);

	names.emplace_back("table_definition");
	return_types.emplace_back(LogicalType::VARCHAR);

	names.emplace_back("applied_at");
	return_types.emplace_back(LogicalType::TIMESTAMP);

	return std::move(bind_data);
}

unique_ptr<GlobalTableFunctionState> CurrentInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
	auto state = make_uniq<CurrentState>();
	const auto &bind_data = input.bind_data->Cast<TableFilterBindData>();
	state->records = SchemaManager::ListCurrentSchemas(context, bind_data.target_schema, bind_data.target_table,
	                                                   bind_data.filter_by_table);
	return std::move(state);
}

void CurrentExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<CurrentState>();
	idx_t count = 0;
	while (state.offset < state.records.size() && count < STANDARD_VECTOR_SIZE) {
		const auto &rec = state.records[state.offset];
		output.SetValue(0, count, Value(rec.target_schema));
		output.SetValue(1, count, Value(rec.target_table));
		output.SetValue(2, count, Value::BIGINT(rec.current_version));
		output.SetValue(3, count, rec.table_definition);
		output.SetValue(4, count, rec.applied_at);
		state.offset++;
		count++;
	}
	output.SetCardinality(count);
}

} // namespace

void RegisterSchemaFunctions(ExtensionLoader &loader) {
	// duck_schema_evolve(table_name, roll_forward_sql, rollback_sql [, schema_name := 'main', description := NULL])
	TableFunctionSet evolve_set("duck_schema_evolve");
	TableFunction evolve_inline({LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::VARCHAR}, EvolveExecute,
	                            EvolveBind, SingleRowInitGlobal);
	evolve_inline.GetSignature()
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_TARGET_SCHEMA))
	    .AddKeywordOnly("description", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	evolve_set.AddFunction(evolve_inline);
	loader.RegisterFunction(evolve_set);

	// duck_schema_rollback(table_name [, steps := 1] [, schema_name := 'main'])
	TableFunctionSet rollback_set("duck_schema_rollback");
	TableFunction rollback_one({LogicalType::VARCHAR}, RollbackExecute, RollbackBind, SingleRowInitGlobal);
	rollback_one.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_TARGET_SCHEMA));
	rollback_set.AddFunction(rollback_one);

	TableFunction rollback_n({LogicalType::VARCHAR, LogicalType::BIGINT}, RollbackExecute, RollbackBind,
	                         SingleRowInitGlobal);
	rollback_n.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_TARGET_SCHEMA));
	rollback_set.AddFunction(rollback_n);
	loader.RegisterFunction(rollback_set);

	// duck_schema_versions([table_name [, schema_name := 'main']])
	TableFunctionSet versions_set("duck_schema_versions");
	TableFunction versions_all({}, VersionsExecute, VersionsBind, VersionsInitGlobal);
	versions_set.AddFunction(versions_all);

	TableFunction versions_table({LogicalType::VARCHAR}, VersionsExecute, VersionsBind, VersionsInitGlobal);
	versions_table.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_TARGET_SCHEMA));
	versions_set.AddFunction(versions_table);
	loader.RegisterFunction(versions_set);

	// duck_schema_current([table_name [, schema_name := 'main']])
	TableFunctionSet current_set("duck_schema_current");
	TableFunction current_all({}, CurrentExecute, CurrentBind, CurrentInitGlobal);
	current_set.AddFunction(current_all);

	TableFunction current_table({LogicalType::VARCHAR}, CurrentExecute, CurrentBind, CurrentInitGlobal);
	current_table.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_TARGET_SCHEMA));
	current_set.AddFunction(current_table);
	loader.RegisterFunction(current_set);
}

} // namespace duckdb
