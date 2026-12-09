#include "schema_functions.hpp"

#include "duckdb/common/constants.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/function/function_set.hpp"
#include "duckdb/function/table_function.hpp"
#include "schema_manager.hpp"

namespace duckdb {

namespace {

string ExtractRequiredString(const Value &val, const char *param_name) {
	if (val.IsNull()) {
		throw InvalidInputException("%s cannot be NULL", param_name);
	}
	return val.GetValue<string>();
}

string ExtractSchemaNamedParam(const named_argument_map_t &named_parameters) {
	auto it = named_parameters.find("schema_name");
	if (it == named_parameters.end()) {
		return DEFAULT_SCHEMA;
	}
	return ExtractRequiredString(it->second, "schema_name");
}

Value ExtractOptionalVarcharParam(const named_argument_map_t &named_parameters, const char *param_name) {
	auto it = named_parameters.find(param_name);
	return it != named_parameters.end() ? it->second : Value(LogicalType::VARCHAR);
}

struct EvolveBindData : public TableFunctionData {
	EvolveRequest request;
};

struct ReplayBindData : public TableFunctionData {
	ReplayRequest request;
};

struct SingleRowState : public GlobalTableFunctionState {
	bool done = false;
};

void AddEvolveOutputColumns(vector<LogicalType> &return_types, vector<Identifier> &names) {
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
	output.SetValue(0, 0, Value(res.target.schema));
	output.SetValue(1, 0, Value(res.target.table));
	output.SetValue(2, 0, Value::BIGINT(res.previous_version));
	output.SetValue(3, 0, Value::BIGINT(res.new_version));
	output.SetValue(4, 0, Value(res.status));
	output.SetValue(5, 0, res.table_definition);
	output.SetCardinality(1);
}

unique_ptr<FunctionData> EvolveBind(ClientContext &context, TableFunctionBindInput &input,
                                    vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	bind_data->request.target = {ExtractSchemaNamedParam(input.named_parameters),
	                             ExtractRequiredString(input.inputs[0], "table_name")};
	bind_data->request.roll_forward_sql = ExtractRequiredString(input.inputs[1], "roll_forward_sql");
	bind_data->request.rollback_sql = ExtractRequiredString(input.inputs[2], "rollback_sql");
	bind_data->request.description = ExtractOptionalVarcharParam(input.named_parameters, "description");
	AddEvolveOutputColumns(return_types, names);
	return std::move(bind_data);
}

unique_ptr<FunctionData> ReplayBind(ClientContext &context, TableFunctionBindInput &input,
                                    vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<ReplayBindData>();
	bind_data->request.target = {ExtractSchemaNamedParam(input.named_parameters),
	                             ExtractRequiredString(input.inputs[0], "table_name")};
	if (input.inputs.size() >= 2) {
		if (input.inputs[1].IsNull()) {
			throw InvalidInputException("target_version cannot be NULL");
		}
		bind_data->request.has_target_version = true;
		bind_data->request.target_version = input.inputs[1].GetValue<int64_t>();
	}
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
	WriteEvolveResult(SchemaManager::EvolveForwardOne(context, bind_data.request), output);
	state.done = true;
}

void ReplayExecute(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &state = data.global_state->Cast<SingleRowState>();
	if (state.done) {
		output.SetCardinality(0);
		return;
	}

	const auto &bind_data = data.bind_data->Cast<ReplayBindData>();
	WriteEvolveResult(SchemaManager::ReplayToVersion(context, bind_data.request), output);
	state.done = true;
}

struct RollbackBindData : public TableFunctionData {
	RollbackRequest request;
};

unique_ptr<FunctionData> RollbackBind(ClientContext &context, TableFunctionBindInput &input,
                                      vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<RollbackBindData>();
	bind_data->request.target = {ExtractSchemaNamedParam(input.named_parameters),
	                             ExtractRequiredString(input.inputs[0], "table_name")};
	if (input.inputs.size() >= 2) {
		if (input.inputs[1].IsNull()) {
			throw InvalidInputException("steps cannot be NULL");
		}
		bind_data->request.steps = input.inputs[1].GetValue<int64_t>();
	}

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

	output.SetValue(0, 0, Value(res.target.schema));
	output.SetValue(1, 0, Value(res.target.table));
	output.SetValue(2, 0, Value::BIGINT(res.from_version));
	output.SetValue(3, 0, Value::BIGINT(res.to_version));
	output.SetValue(4, 0, Value::BIGINT(res.rolled_back_count));
	output.SetValue(5, 0, res.table_definition);
	output.SetCardinality(1);
	state.done = true;
}

} // namespace

void RegisterSchemaFunctions(ExtensionLoader &loader) {
	TableFunctionSet evolve_set("duck_schema_evolve");
	TableFunction evolve_inline({LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::VARCHAR}, EvolveExecute,
	                            EvolveBind, SingleRowInitGlobal);
	evolve_inline.GetSignature()
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA))
	    .AddKeywordOnly("description", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	evolve_set.AddFunction(evolve_inline);

	TableFunction replay_one({LogicalType::VARCHAR}, ReplayExecute, ReplayBind, SingleRowInitGlobal);
	replay_one.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	evolve_set.AddFunction(replay_one);

	TableFunction replay_to({LogicalType::VARCHAR, LogicalType::BIGINT}, ReplayExecute, ReplayBind,
	                        SingleRowInitGlobal);
	replay_to.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	evolve_set.AddFunction(replay_to);
	loader.RegisterFunction(evolve_set);

	TableFunctionSet rollback_set("duck_schema_rollback");
	TableFunction rollback_one({LogicalType::VARCHAR}, RollbackExecute, RollbackBind, SingleRowInitGlobal);
	rollback_one.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	rollback_set.AddFunction(rollback_one);

	TableFunction rollback_n({LogicalType::VARCHAR, LogicalType::BIGINT}, RollbackExecute, RollbackBind,
	                         SingleRowInitGlobal);
	rollback_n.GetSignature().AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_SCHEMA));
	rollback_set.AddFunction(rollback_n);
	loader.RegisterFunction(rollback_set);
}

} // namespace duckdb
