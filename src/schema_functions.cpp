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

struct EvolveBindData : public TableFunctionData {
	EvolveRequest request;

	unique_ptr<FunctionData> Copy() const override {
		auto copy = make_uniq<EvolveBindData>();
		copy->request = request;
		return std::move(copy);
	}

	bool Equals(const FunctionData &other_p) const override {
		const auto &other = other_p.Cast<EvolveBindData>();
		return request.target_schema == other.request.target_schema &&
		       request.target_table == other.request.target_table &&
		       request.roll_forward_sql == other.request.roll_forward_sql &&
		       request.rollback_sql == other.request.rollback_sql && request.description == other.request.description;
	}
};

struct SingleRowState : public GlobalTableFunctionState {
	bool done = false;
};

unique_ptr<FunctionData> EvolveBind(ClientContext &context, TableFunctionBindInput &input,
                                    vector<LogicalType> &return_types, vector<Identifier> &names) {
	auto bind_data = make_uniq<EvolveBindData>();
	bind_data->request.target_table = ExtractRequiredString(input.inputs[0], "table_name");
	bind_data->request.roll_forward_sql = ExtractRequiredString(input.inputs[1], "roll_forward_sql");
	bind_data->request.rollback_sql = ExtractRequiredString(input.inputs[2], "rollback_sql");
	bind_data->request.target_schema = ExtractSchemaNamedParam(input.named_parameters);
	bind_data->request.description = ExtractOptionalVarcharParam(input.named_parameters, "description");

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
	auto res = SchemaManager::EvolveForwardOne(context, bind_data.request);

	output.SetValue(0, 0, Value(res.target_schema));
	output.SetValue(1, 0, Value(res.target_table));
	output.SetValue(2, 0, Value::BIGINT(res.previous_version));
	output.SetValue(3, 0, Value::BIGINT(res.new_version));
	output.SetValue(4, 0, Value(res.status));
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
	    .AddKeywordOnly("schema_name", LogicalType::VARCHAR, Value(DEFAULT_TARGET_SCHEMA))
	    .AddKeywordOnly("description", LogicalType::VARCHAR, Value(LogicalType::VARCHAR));
	evolve_set.AddFunction(evolve_inline);
	loader.RegisterFunction(evolve_set);
}

} // namespace duckdb
