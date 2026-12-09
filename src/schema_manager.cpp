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

void RequireAutoCommit(ClientContext &context, const char *operation) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("%s cannot be called inside an explicit transaction", operation);
	}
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

bool MetadataTableExists(Connection &conn) {
	vector<Value> params = {Value(DUCK_SCHEMA_METADATA_SCHEMA), Value(DUCK_SCHEMA_VERSIONS_TABLE)};
	auto res = ExecutePreparedOrThrow(
	    conn, "SELECT 1 FROM duckdb_tables() WHERE schema_name = $1 AND table_name = $2 LIMIT 1;", params,
	    "Failed to check metadata table");
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return true;
		}
	}
	return false;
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
	RequireAutoCommit(context, "duck_schema_evolve");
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

RollbackResult SchemaManager::RollbackN(ClientContext &context, const string &target_schema, const string &target_table,
                                        int64_t steps) {
	RequireAutoCommit(context, "duck_schema_rollback");
	ValidateIdentifier(target_schema, "schema_name");
	ValidateIdentifier(target_table, "table_name");

	if (steps <= 0) {
		throw InvalidInputException("steps must be greater than 0");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	ExecuteSQLOrThrow(conn, "BEGIN TRANSACTION;", "Failed to begin transaction");

	try {
		EnsureMetadataInitialized(conn);

		const string select_applied_sql = string("SELECT version, rollback_sql FROM ") + DUCK_SCHEMA_METADATA_SCHEMA +
		                                  "." + DUCK_SCHEMA_VERSIONS_TABLE +
		                                  " WHERE target_schema = $1 AND target_table = $2 AND status = 'APPLIED' "
		                                  "ORDER BY version DESC;";
		vector<Value> select_params = {Value(target_schema), Value(target_table)};
		auto res = ExecutePreparedOrThrow(conn, select_applied_sql, select_params, "Failed to query applied versions");

		struct AppliedVersion {
			int64_t version;
			string rollback_sql;
		};
		vector<AppliedVersion> applied_versions;
		while (auto chunk = res->Fetch()) {
			for (idx_t row = 0; row < chunk->size(); row++) {
				applied_versions.push_back(
				    {chunk->GetValue(0, row).GetValue<int64_t>(), chunk->GetValue(1, row).GetValue<string>()});
			}
		}

		if (applied_versions.empty()) {
			throw InvalidInputException("No applied versions found for table '%s.%s'", target_schema, target_table);
		}
		if (static_cast<idx_t>(steps) > applied_versions.size()) {
			throw InvalidInputException("Cannot rollback %lld version(s) for table '%s.%s': only %llu applied "
			                            "version(s) available",
			                            steps, target_schema, target_table,
			                            static_cast<unsigned long long>(applied_versions.size()));
		}

		const int64_t from_version = applied_versions[0].version;
		const int64_t to_version =
		    (static_cast<idx_t>(steps) < applied_versions.size()) ? applied_versions[steps].version : 0;

		const string mark_rolled_back_sql = string("UPDATE ") + DUCK_SCHEMA_METADATA_SCHEMA + "." +
		                                    DUCK_SCHEMA_VERSIONS_TABLE +
		                                    " SET status = 'ROLLED_BACK', rolled_back_at = CURRENT_TIMESTAMP "
		                                    "WHERE target_schema = $1 AND target_table = $2 AND version = $3;";

		for (int64_t i = 0; i < steps; i++) {
			const auto &entry = applied_versions[static_cast<idx_t>(i)];
			ExecuteSQLOrThrow(conn, entry.rollback_sql,
			                  StringUtil::Format("Failed to execute rollback_sql for version %lld", entry.version));

			vector<Value> update_params = {Value(target_schema), Value(target_table), Value::BIGINT(entry.version)};
			ExecutePreparedOrThrow(conn, mark_rolled_back_sql, update_params, "Failed to update version status");
		}

		Value table_def = FetchTableDefinition(conn, target_schema, target_table);

		ExecuteSQLOrThrow(conn, "COMMIT;", "Failed to commit schema rollback");

		RollbackResult result;
		result.target_schema = target_schema;
		result.target_table = target_table;
		result.from_version = from_version;
		result.to_version = to_version;
		result.rolled_back_count = steps;
		result.table_definition = std::move(table_def);
		return result;
	} catch (...) {
		conn.Query("ROLLBACK;");
		throw;
	}
}

vector<VersionRecord> SchemaManager::ListVersions(ClientContext &context, const string &target_schema,
                                                  const string &target_table, bool filter_by_table) {
	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	if (!MetadataTableExists(conn)) {
		return {};
	}

	string sql = string("SELECT target_schema, target_table, version, status, roll_forward_sql, rollback_sql, "
	                    "roll_forward_source, rollback_source, table_definition, description, applied_at, "
	                    "rolled_back_at FROM ") +
	             DUCK_SCHEMA_METADATA_SCHEMA + "." + DUCK_SCHEMA_VERSIONS_TABLE;
	vector<Value> params;
	if (filter_by_table) {
		sql += " WHERE target_schema = $1 AND target_table = $2";
		params.emplace_back(target_schema);
		params.emplace_back(target_table);
	}
	sql += " ORDER BY target_schema, target_table, version;";

	auto res = ExecutePreparedOrThrow(conn, sql, params, "Failed to list schema versions");
	vector<VersionRecord> records;
	while (auto chunk = res->Fetch()) {
		for (idx_t row = 0; row < chunk->size(); row++) {
			VersionRecord rec;
			rec.target_schema = chunk->GetValue(0, row).GetValue<string>();
			rec.target_table = chunk->GetValue(1, row).GetValue<string>();
			rec.version = chunk->GetValue(2, row).GetValue<int64_t>();
			rec.status = chunk->GetValue(3, row).GetValue<string>();
			rec.roll_forward_sql = chunk->GetValue(4, row).GetValue<string>();
			rec.rollback_sql = chunk->GetValue(5, row).GetValue<string>();
			rec.roll_forward_source = chunk->GetValue(6, row);
			rec.rollback_source = chunk->GetValue(7, row);
			rec.table_definition = chunk->GetValue(8, row);
			rec.description = chunk->GetValue(9, row);
			rec.applied_at = chunk->GetValue(10, row);
			rec.rolled_back_at = chunk->GetValue(11, row);
			records.push_back(std::move(rec));
		}
	}
	return records;
}

vector<CurrentSchemaRecord> SchemaManager::ListCurrentSchemas(ClientContext &context, const string &target_schema,
                                                              const string &target_table, bool filter_by_table) {
	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	if (!MetadataTableExists(conn)) {
		return {};
	}

	string sql = string("SELECT target_schema, target_table, version, table_definition, applied_at "
	                    "FROM (SELECT target_schema, target_table, version, table_definition, applied_at, "
	                    "ROW_NUMBER() OVER (PARTITION BY target_schema, target_table ORDER BY version DESC) AS rn "
	                    "FROM ") +
	             DUCK_SCHEMA_METADATA_SCHEMA + "." + DUCK_SCHEMA_VERSIONS_TABLE + " WHERE status = 'APPLIED'";
	vector<Value> params;
	if (filter_by_table) {
		sql += " AND target_schema = $1 AND target_table = $2";
		params.emplace_back(target_schema);
		params.emplace_back(target_table);
	}
	sql += ") sub WHERE rn = 1 ORDER BY target_schema, target_table;";

	auto res = ExecutePreparedOrThrow(conn, sql, params, "Failed to query current table schemas");
	vector<CurrentSchemaRecord> records;
	while (auto chunk = res->Fetch()) {
		for (idx_t row = 0; row < chunk->size(); row++) {
			CurrentSchemaRecord rec;
			rec.target_schema = chunk->GetValue(0, row).GetValue<string>();
			rec.target_table = chunk->GetValue(1, row).GetValue<string>();
			rec.current_version = chunk->GetValue(2, row).GetValue<int64_t>();
			rec.table_definition = chunk->GetValue(3, row);
			rec.applied_at = chunk->GetValue(4, row);
			records.push_back(std::move(rec));
		}
	}
	return records;
}

} // namespace duckdb
