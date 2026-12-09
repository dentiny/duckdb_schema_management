#pragma once

#include "duckdb/common/types/value.hpp"
#include "duckdb/main/client_context.hpp"

namespace duckdb {

struct EvolveRequest {
	string target_schema;
	string target_table;
	string roll_forward_sql;
	string rollback_sql;
	Value roll_forward_source = Value(LogicalType::VARCHAR);
	Value rollback_source = Value(LogicalType::VARCHAR);
	Value description = Value(LogicalType::VARCHAR);
};

struct EvolveResult {
	string target_schema;
	string target_table;
	int64_t previous_version = 0;
	int64_t new_version = 0;
	string status;
	Value table_definition;
};

class SchemaManager {
public:
	static EvolveResult EvolveForwardOne(ClientContext &context, const EvolveRequest &request);
};

} // namespace duckdb
