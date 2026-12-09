#include "schema_manager.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/main/connection.hpp"
#include "duckdb/main/database.hpp"
#include "duckdb/transaction/meta_transaction.hpp"
#include "embedded_sql.hpp"
#include "schema_metadata.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace duckdb {

namespace {

bool IsBlank(const string &input) {
	return std::all_of(input.begin(), input.end(), [](unsigned char c) { return std::isspace(c) != 0; });
}

void ValidateTableIdentifier(const TableIdentifier &target) {
	if (IsBlank(target.schema)) {
		throw InvalidInputException("schema_name cannot be empty");
	}
	if (IsBlank(target.table)) {
		throw InvalidInputException("table_name cannot be empty");
	}
}

unique_ptr<QueryResult> ExecuteSQLOrThrow(Connection &conn, const string &query, const string &error_prefix) {
	auto res = conn.Query(query);
	if (res->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, res->GetError());
	}
	return res;
}

template <typename... Args>
unique_ptr<QueryResult> ExecutePreparedOrThrow(Connection &conn, const string &query, const string &error_prefix,
                                               Args &&...args) {
	auto stmt = conn.Prepare(query);
	if (stmt->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, stmt->GetError());
	}
	vector<Value> params;
	params.reserve(sizeof...(Args));
	(params.emplace_back(std::forward<Args>(args)), ...);
	auto res = stmt->Execute(params);
	if (res->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, res->GetError());
	}
	return res;
}

Value FetchTableDefinition(Connection &conn, const TableIdentifier &target) {
	auto res = ExecutePreparedOrThrow(conn, sql::FETCH_TABLE_DEFINITION, "Failed to query table definition",
	                                  target.schema, target.table);
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return chunk->GetValue(0, 0);
		}
	}
	return Value(LogicalType::VARCHAR);
}

int64_t GetCurrentAppliedVersion(Connection &conn, const TableIdentifier &target) {
	auto res = ExecutePreparedOrThrow(conn, sql::GET_CURRENT_APPLIED_VERSION, "Failed to query current schema version",
	                                  target.schema, target.table);
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return chunk->GetValue(0, 0).GetValue<int64_t>();
		}
	}
	return 0;
}

} // namespace

EvolveResult SchemaManager::EvolveForwardOne(ClientContext &context, const EvolveRequest &request) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("duck_schema_evolve cannot be called inside an explicit transaction");
	}
	ValidateTableIdentifier(request.target);
	if (IsBlank(request.roll_forward_sql)) {
		throw InvalidInputException("roll_forward_sql cannot be empty");
	}
	if (IsBlank(request.rollback_sql)) {
		throw InvalidInputException("rollback_sql cannot be empty");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	conn.BeginTransaction();

	EnsureMetadataInitialized(conn);

	const int64_t current_version = GetCurrentAppliedVersion(conn, request.target);
	const int64_t next_version = current_version + 1;

	ExecutePreparedOrThrow(conn, sql::DELETE_FUTURE_VERSIONS, "Failed to truncate rolled-back versions",
	                       request.target.schema, request.target.table, Value::BIGINT(current_version));

	ExecuteSQLOrThrow(conn, request.roll_forward_sql,
	                  StringUtil::Format("Failed to execute roll_forward_sql for version %lld", next_version));

	Value table_def = FetchTableDefinition(conn, request.target);

	ExecutePreparedOrThrow(conn, sql::INSERT_SCHEMA_VERSION, "Failed to record schema version", request.target.schema,
	                       request.target.table, Value::BIGINT(next_version), request.roll_forward_sql,
	                       request.rollback_sql, request.roll_forward_source, request.rollback_source, table_def,
	                       request.description);

	conn.Commit();

	EvolveResult result;
	result.target = request.target;
	result.previous_version = current_version;
	result.new_version = next_version;
	result.status = STATUS_APPLIED;
	result.table_definition = std::move(table_def);
	return result;
}

EvolveResult SchemaManager::ReplayToVersion(ClientContext &context, const ReplayRequest &request) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("duck_schema_evolve cannot be called inside an explicit transaction");
	}
	ValidateTableIdentifier(request.target);

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	conn.BeginTransaction();

	EnsureMetadataInitialized(conn);

	const int64_t current_version = GetCurrentAppliedVersion(conn, request.target);
	const int64_t target_version = request.has_target_version ? request.target_version : (current_version + 1);
	if (target_version <= current_version) {
		throw InvalidInputException("target_version (%lld) must be greater than current version (%lld)", target_version,
		                            current_version);
	}

	auto res = ExecutePreparedOrThrow(conn, sql::LIST_VERSIONS_IN_RANGE, "Failed to query stored schema versions",
	                                  request.target.schema, request.target.table, Value::BIGINT(current_version),
	                                  Value::BIGINT(target_version));

	struct StoredVersion {
		int64_t version;
		string roll_forward_sql;
	};
	vector<StoredVersion> versions;
	while (auto chunk = res->Fetch()) {
		for (idx_t row = 0; row < chunk->size(); row++) {
			versions.push_back(
			    {chunk->GetValue(0, row).GetValue<int64_t>(), chunk->GetValue(1, row).GetValue<string>()});
		}
	}

	const int64_t expected_count = target_version - current_version;
	for (int64_t i = 0; i < expected_count; i++) {
		const int64_t expected_version = current_version + 1 + i;
		if (static_cast<idx_t>(i) >= versions.size() || versions[static_cast<idx_t>(i)].version != expected_version) {
			throw InvalidInputException("Missing stored roll_forward_sql for table '%s.%s' version %lld",
			                            request.target.schema, request.target.table, expected_version);
		}
	}

	Value table_def(LogicalType::VARCHAR);
	for (const auto &entry : versions) {
		ExecuteSQLOrThrow(conn, entry.roll_forward_sql,
		                  StringUtil::Format("Failed to execute roll_forward_sql for version %lld", entry.version));
		table_def = FetchTableDefinition(conn, request.target);
		ExecutePreparedOrThrow(conn, sql::MARK_VERSION_APPLIED, "Failed to mark version applied", request.target.schema,
		                       request.target.table, Value::BIGINT(entry.version), table_def);
	}

	conn.Commit();

	EvolveResult result;
	result.target = request.target;
	result.previous_version = current_version;
	result.new_version = target_version;
	result.status = STATUS_APPLIED;
	result.table_definition = std::move(table_def);
	return result;
}

RollbackResult SchemaManager::RollbackN(ClientContext &context, const RollbackRequest &request) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("duck_schema_rollback cannot be called inside an explicit transaction");
	}
	ValidateTableIdentifier(request.target);
	if (request.steps <= 0) {
		throw InvalidInputException("steps must be greater than 0");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	conn.BeginTransaction();

	EnsureMetadataInitialized(conn);

	auto res = ExecutePreparedOrThrow(conn, sql::LIST_APPLIED_VERSIONS_DESC, "Failed to query applied versions",
	                                  request.target.schema, request.target.table);

	struct AppliedVersion {
		int64_t version;
		string rollback_sql;
	};
	vector<AppliedVersion> applied;
	while (auto chunk = res->Fetch()) {
		for (idx_t row = 0; row < chunk->size(); row++) {
			applied.push_back(
			    {chunk->GetValue(0, row).GetValue<int64_t>(), chunk->GetValue(1, row).GetValue<string>()});
		}
	}

	if (applied.empty()) {
		throw InvalidInputException("No applied versions found for table '%s.%s'", request.target.schema,
		                            request.target.table);
	}
	if (static_cast<idx_t>(request.steps) > applied.size()) {
		throw InvalidInputException(
		    "Cannot rollback %lld version(s) for table '%s.%s': only %llu applied version(s) available", request.steps,
		    request.target.schema, request.target.table, static_cast<unsigned long long>(applied.size()));
	}

	const int64_t from_version = applied[0].version;
	const int64_t to_version =
	    (static_cast<idx_t>(request.steps) < applied.size()) ? applied[static_cast<idx_t>(request.steps)].version : 0;

	for (int64_t i = 0; i < request.steps; i++) {
		const auto &entry = applied[static_cast<idx_t>(i)];
		ExecuteSQLOrThrow(conn, entry.rollback_sql,
		                  StringUtil::Format("Failed to execute rollback_sql for version %lld", entry.version));
		ExecutePreparedOrThrow(conn, sql::MARK_VERSION_ROLLED_BACK, "Failed to mark version rolled back",
		                       request.target.schema, request.target.table, Value::BIGINT(entry.version));
	}

	Value table_def = FetchTableDefinition(conn, request.target);

	conn.Commit();

	RollbackResult result;
	result.target = request.target;
	result.from_version = from_version;
	result.to_version = to_version;
	result.rolled_back_count = request.steps;
	result.table_definition = std::move(table_def);
	return result;
}

TableVersionInfo SchemaManager::GetTableVersion(ClientContext &context, const TableIdentifier &target) {
	ValidateTableIdentifier(target);

	TableVersionInfo info;
	info.target = target;

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	EnsureMetadataInitialized(conn);

	auto res = ExecutePreparedOrThrow(conn, sql::GET_TABLE_VERSION_INFO, "Failed to query table version info",
	                                  target.schema, target.table);
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			info.current_version = chunk->GetValue(0, 0).GetValue<int64_t>();
			info.latest_stored_version = chunk->GetValue(1, 0).GetValue<int64_t>();
			info.table_definition = chunk->GetValue(2, 0);
			info.description = chunk->GetValue(3, 0);
			info.applied_at = chunk->GetValue(4, 0);
			break;
		}
	}
	return info;
}

vector<TableVersionInfo> SchemaManager::ListTableVersions(ClientContext &context, const Value &schema_filter) {
	if (!schema_filter.IsNull() && IsBlank(schema_filter.GetValue<string>())) {
		throw InvalidInputException("schema_name cannot be empty");
	}

	vector<TableVersionInfo> results;
	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	EnsureMetadataInitialized(conn);

	auto res =
	    ExecutePreparedOrThrow(conn, sql::LIST_ALL_TABLE_VERSIONS, "Failed to list table versions", schema_filter);
	while (auto chunk = res->Fetch()) {
		for (idx_t row = 0; row < chunk->size(); row++) {
			TableVersionInfo info;
			info.target.schema = chunk->GetValue(0, row).GetValue<string>();
			info.target.table = chunk->GetValue(1, row).GetValue<string>();
			info.current_version = chunk->GetValue(2, row).GetValue<int64_t>();
			info.latest_stored_version = chunk->GetValue(3, row).GetValue<int64_t>();
			info.table_definition = chunk->GetValue(4, row);
			info.description = chunk->GetValue(5, row);
			info.applied_at = chunk->GetValue(6, row);
			results.push_back(std::move(info));
		}
	}
	return results;
}

} // namespace duckdb
