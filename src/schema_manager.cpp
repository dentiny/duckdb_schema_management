#include "schema_manager.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/main/connection.hpp"
#include "duckdb/main/database.hpp"
#include "duckdb/transaction/meta_transaction.hpp"
#include "schema_metadata.hpp"

namespace duckdb {

namespace {

string TrimCopy(const string &input) {
	string copy = input;
	StringUtil::Trim(copy);
	return copy;
}

void ValidateIdentifier(const string &value, const char *field_name) {
	if (TrimCopy(value).empty()) {
		throw InvalidInputException("%s cannot be empty", field_name);
	}
}

unique_ptr<QueryResult> ExecuteSQLOrThrow(Connection &conn, const string &sql, const string &error_prefix) {
	auto res = conn.Query(sql);
	if (res->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, res->GetError());
	}
	return res;
}

unique_ptr<QueryResult> ExecutePreparedOrThrow(Connection &conn, const string &sql, vector<Value> &params,
                                               const string &error_prefix) {
	auto stmt = conn.Prepare(sql);
	if (stmt->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, stmt->GetError());
	}
	auto res = stmt->Execute(params);
	if (res->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, res->GetError());
	}
	return res;
}

Value FetchTableDefinition(Connection &conn, const string &target_schema, const string &target_table) {
	vector<Value> params = {Value(target_schema), Value(target_table)};
	auto res = ExecutePreparedOrThrow(
	    conn, "SELECT sql FROM duckdb_tables() WHERE schema_name = $1 AND table_name = $2 LIMIT 1;", params,
	    "Failed to query table definition");
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return chunk->GetValue(0, 0);
		}
	}
	return Value(LogicalType::VARCHAR);
}

int64_t GetCurrentAppliedVersion(Connection &conn, const string &target_schema, const string &target_table) {
	const string sql = string("SELECT COALESCE(MAX(version), 0) FROM ") + DUCK_SCHEMA_METADATA_SCHEMA + "." +
	                   DUCK_SCHEMA_VERSIONS_TABLE +
	                   " WHERE target_schema = $1 AND target_table = $2 AND status = 'APPLIED';";
	vector<Value> params = {Value(target_schema), Value(target_table)};
	auto res = ExecutePreparedOrThrow(conn, sql, params, "Failed to query current schema version");
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return chunk->GetValue(0, 0).GetValue<int64_t>();
		}
	}
	return 0;
}

} // namespace

EvolveResult SchemaManager::EvolveForwardOne(ClientContext &context, const string &target_schema,
                                             const string &target_table, const string &roll_forward_sql,
                                             const string &rollback_sql, const Value &roll_forward_source,
                                             const Value &rollback_source, const Value &description) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("duck_schema_evolve cannot be called inside an explicit transaction");
	}
	ValidateIdentifier(target_schema, "schema_name");
	ValidateIdentifier(target_table, "table_name");
	if (TrimCopy(roll_forward_sql).empty()) {
		throw InvalidInputException("roll_forward_sql cannot be empty");
	}
	if (TrimCopy(rollback_sql).empty()) {
		throw InvalidInputException("rollback_sql cannot be empty");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	ExecuteSQLOrThrow(conn, "BEGIN TRANSACTION;", "Failed to begin transaction");

	try {
		EnsureMetadataInitialized(conn);

		const int64_t current_version = GetCurrentAppliedVersion(conn, target_schema, target_table);
		const int64_t next_version = current_version + 1;

		// Providing new SQL after a rollback truncates any previously rolled-back future versions.
		const string delete_future_sql = string("DELETE FROM ") + DUCK_SCHEMA_METADATA_SCHEMA + "." +
		                                 DUCK_SCHEMA_VERSIONS_TABLE +
		                                 " WHERE target_schema = $1 AND target_table = $2 AND version > $3;";
		vector<Value> delete_params = {Value(target_schema), Value(target_table), Value::BIGINT(current_version)};
		ExecutePreparedOrThrow(conn, delete_future_sql, delete_params, "Failed to truncate rolled-back versions");

		ExecuteSQLOrThrow(conn, roll_forward_sql,
		                  StringUtil::Format("Failed to execute roll_forward_sql for version %lld", next_version));

		Value table_def = FetchTableDefinition(conn, target_schema, target_table);

		const string insert_sql = string("INSERT INTO ") + DUCK_SCHEMA_METADATA_SCHEMA + "." +
		                          DUCK_SCHEMA_VERSIONS_TABLE +
		                          " (target_schema, target_table, version, roll_forward_sql, rollback_sql, "
		                          "roll_forward_source, rollback_source, table_definition, status, description, "
		                          "applied_at, rolled_back_at) "
		                          "VALUES ($1, $2, $3, $4, $5, $6, $7, $8, 'APPLIED', $9, CURRENT_TIMESTAMP, NULL);";
		vector<Value> insert_params = {Value(target_schema),    Value(target_table), Value::BIGINT(next_version),
		                               Value(roll_forward_sql), Value(rollback_sql), roll_forward_source,
		                               rollback_source,         table_def,           description};
		ExecutePreparedOrThrow(conn, insert_sql, insert_params, "Failed to record schema version");

		ExecuteSQLOrThrow(conn, "COMMIT;", "Failed to commit schema evolution");

		EvolveResult result;
		result.target_schema = target_schema;
		result.target_table = target_table;
		result.previous_version = current_version;
		result.new_version = next_version;
		result.status = "APPLIED";
		result.table_definition = std::move(table_def);
		return result;
	} catch (...) {
		conn.Query("ROLLBACK;");
		throw;
	}
}

} // namespace duckdb
