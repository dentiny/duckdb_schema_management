#pragma once

#include "duckdb/common/types/value.hpp"
#include "duckdb/main/client_context.hpp"

namespace duckdb {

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
	static EvolveResult EvolveForwardOne(ClientContext &context, const string &target_schema,
	                                     const string &target_table, const string &roll_forward_sql,
	                                     const string &rollback_sql, const Value &roll_forward_source,
	                                     const Value &rollback_source, const Value &description);
};

} // namespace duckdb
