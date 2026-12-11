#pragma once

#include "duckdb/common/types/value.hpp"
#include "duckdb/main/client_context.hpp"

#include <string_view>

namespace duckdb {

constexpr std::string_view STATUS_APPLIED = "APPLIED";

struct TableIdentifier {
	string catalog;
	string schema;
	string table;

	bool operator==(const TableIdentifier &other) const {
		return catalog == other.catalog && schema == other.schema && table == other.table;
	}
};

struct EvolveRequest {
	TableIdentifier target;
	string roll_forward_sql;
	string rollback_sql;
	Value roll_forward_source = Value(LogicalType::VARCHAR);
	Value rollback_source = Value(LogicalType::VARCHAR);
	Value description = Value(LogicalType::VARCHAR);
};

struct EvolveResult {
	TableIdentifier target;
	int64_t previous_version = 0;
	int64_t new_version = 0;
	std::string_view status;
	Value table_definition;
};

struct RollbackRequest {
	TableIdentifier target;
	int64_t steps = 1;
};

struct ReplayRequest {
	TableIdentifier target;
	bool has_target_version = false;
	int64_t target_version = 0; // inclusive
};

struct RollbackResult {
	TableIdentifier target;
	int64_t from_version = 0; // inclusive
	int64_t to_version = 0;   // exclusive
	int64_t rolled_back_count = 0;
	Value table_definition;
};

struct TableVersionInfo {
	TableIdentifier target;
	int64_t current_version = 0;
	int64_t latest_stored_version = 0;
	Value table_definition = Value(LogicalType::VARCHAR);
	Value description = Value(LogicalType::VARCHAR);
	Value applied_at = Value(LogicalType::TIMESTAMP);
};

class SchemaManager {
public:
	// Applies a new roll-forward SQL version (cur + 1), truncating any rolled-back future versions.
	static EvolveResult EvolveForwardOne(ClientContext &context, const EvolveRequest &request);
	// Replays stored roll-forward SQL versions from current version up to target_version (or cur + 1).
	static EvolveResult ReplayToVersion(ClientContext &context, const ReplayRequest &request);
	// Rolls back N applied versions in reverse order, preserving stored SQL as ROLLED_BACK.
	static RollbackResult RollbackN(ClientContext &context, const RollbackRequest &request);
	// Returns current applied and latest stored version info for a single table.
	static TableVersionInfo GetTableVersion(ClientContext &context, const TableIdentifier &target);
	// Lists version info for all tracked tables, optionally filtered by catalog_name and/or schema_name (NULL for all).
	static vector<TableVersionInfo> ListTableVersions(ClientContext &context, const Value &catalog_filter,
	                                                  const Value &schema_filter);
};

} // namespace duckdb
