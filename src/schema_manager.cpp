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

	try {
		EnsureMetadataInitialized(conn);

		const int64_t current_version = GetCurrentAppliedVersion(conn, request.target);
		const int64_t next_version = current_version + 1;

		ExecutePreparedOrThrow(conn, sql::DELETE_FUTURE_VERSIONS, "Failed to truncate rolled-back versions",
		                       request.target.schema, request.target.table, Value::BIGINT(current_version));

		ExecuteSQLOrThrow(conn, request.roll_forward_sql,
		                  StringUtil::Format("Failed to execute roll_forward_sql for version %lld", next_version));

		Value table_def = FetchTableDefinition(conn, request.target);

		ExecutePreparedOrThrow(conn, sql::INSERT_SCHEMA_VERSION, "Failed to record schema version",
		                       request.target.schema, request.target.table, Value::BIGINT(next_version),
		                       request.roll_forward_sql, request.rollback_sql, request.roll_forward_source,
		                       request.rollback_source, table_def, request.description);

		conn.Commit();

		EvolveResult result;
		result.target = request.target;
		result.previous_version = current_version;
		result.new_version = next_version;
		result.status = "APPLIED";
		result.table_definition = std::move(table_def);
		return result;
	} catch (...) {
		if (!conn.IsAutoCommit()) {
			try {
				conn.Rollback();
			} catch (...) {
			}
		}
		throw;
	}
}

} // namespace duckdb
