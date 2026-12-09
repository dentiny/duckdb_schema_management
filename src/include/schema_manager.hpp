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

struct RollbackResult {
	string target_schema;
	string target_table;
	int64_t from_version = 0;
	int64_t to_version = 0;
	int64_t rolled_back_count = 0;
	Value table_definition;
};

struct VersionRecord {
	string target_schema;
	string target_table;
	int64_t version = 0;
	string status;
	string roll_forward_sql;
	string rollback_sql;
	Value roll_forward_source;
	Value rollback_source;
	Value table_definition;
	Value description;
	Value applied_at;
	Value rolled_back_at;
};

struct CurrentSchemaRecord {
	string target_schema;
	string target_table;
	int64_t current_version = 0;
	Value table_definition;
	Value applied_at;
};

class SchemaManager {
public:
	static EvolveResult EvolveForwardOne(ClientContext &context, const string &target_schema,
	                                     const string &target_table, const string &roll_forward_sql,
	                                     const string &rollback_sql, const Value &roll_forward_source,
	                                     const Value &rollback_source, const Value &description);

	static RollbackResult RollbackN(ClientContext &context, const string &target_schema, const string &target_table,
	                                int64_t steps);

	static vector<VersionRecord> ListVersions(ClientContext &context, const string &target_schema,
	                                          const string &target_table, bool filter_by_table);

	static vector<CurrentSchemaRecord> ListCurrentSchemas(ClientContext &context, const string &target_schema,
	                                                      const string &target_table, bool filter_by_table);
};

} // namespace duckdb
