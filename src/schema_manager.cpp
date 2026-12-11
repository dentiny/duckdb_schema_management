#include "schema_manager.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/main/attached_database.hpp"
#include "duckdb/main/connection.hpp"
#include "duckdb/main/database.hpp"
#include "duckdb/main/database_manager.hpp"
#include "duckdb/parser/keyword_helper.hpp"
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

string ResolveCatalogName(ClientContext &context, const string &catalog) {
	if (IsBlank(catalog)) {
		throw InvalidInputException("catalog_name cannot be empty");
	}
	auto attached_db = DatabaseManager::Get(context).GetDatabase(Identifier(catalog));
	if (!attached_db) {
		throw InvalidInputException("Catalog '%s' does not exist", catalog);
	}
	return attached_db->GetName().GetIdentifierName();
}

TableIdentifier ResolveTableIdentifier(ClientContext &context, const TableIdentifier &target) {
	TableIdentifier resolved;
	resolved.catalog = ResolveCatalogName(context, target.catalog);
	if (IsBlank(target.schema)) {
		throw InvalidInputException("schema_name cannot be empty");
	}
	if (IsBlank(target.table)) {
		throw InvalidInputException("table_name cannot be empty");
	}
	resolved.schema = target.schema;
	resolved.table = target.table;
	return resolved;
}

unique_ptr<QueryResult> ExecuteSQLOrThrow(Connection &conn, const string &query, const string &error_prefix) {
	auto res = conn.Query(query);
	if (res->HasError()) {
		throw InvalidInputException("%s: %s", error_prefix, res->GetError());
	}
	return res;
}

void UseCatalog(Connection &conn, const string &catalog) {
	ExecuteSQLOrThrow(conn, "USE " + KeywordHelper::WriteQuoted(catalog, '"'),
	                  StringUtil::Format("Failed to switch to catalog '%s'", catalog));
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
	                                  target.catalog, target.schema, target.table);
	while (auto chunk = res->Fetch()) {
		if (chunk->size() > 0) {
			return chunk->GetValue(0, 0);
		}
	}
	return Value(LogicalType::VARCHAR);
}

int64_t GetCurrentAppliedVersion(Connection &conn, const TableIdentifier &target) {
	auto res = ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::GET_CURRENT_APPLIED_VERSION, target.catalog),
	                                  "Failed to query current schema version", target.schema, target.table);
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
	const TableIdentifier target = ResolveTableIdentifier(context, request.target);
	if (IsBlank(request.roll_forward_sql)) {
		throw InvalidInputException("roll_forward_sql cannot be empty");
	}
	if (IsBlank(request.rollback_sql)) {
		throw InvalidInputException("rollback_sql cannot be empty");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	UseCatalog(conn, target.catalog);
	conn.BeginTransaction();

	EnsureMetadataInitialized(conn, target.catalog);

	const int64_t current_version = GetCurrentAppliedVersion(conn, target);
	const int64_t next_version = current_version + 1;

	ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::DELETE_FUTURE_VERSIONS, target.catalog),
	                       "Failed to truncate rolled-back versions", target.schema, target.table,
	                       Value::BIGINT(current_version));

	ExecuteSQLOrThrow(conn, request.roll_forward_sql,
	                  StringUtil::Format("Failed to execute roll_forward_sql for version %lld", next_version));

	Value table_def = FetchTableDefinition(conn, target);

	ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::INSERT_SCHEMA_VERSION, target.catalog),
	                       "Failed to record schema version", target.schema, target.table, Value::BIGINT(next_version),
	                       request.roll_forward_sql, request.rollback_sql, request.roll_forward_source,
	                       request.rollback_source, table_def, request.description);

	conn.Commit();

	EvolveResult result;
	result.target = target;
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
	const TableIdentifier target = ResolveTableIdentifier(context, request.target);

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	UseCatalog(conn, target.catalog);
	conn.BeginTransaction();

	EnsureMetadataInitialized(conn, target.catalog);

	const int64_t current_version = GetCurrentAppliedVersion(conn, target);
	const int64_t target_version = request.has_target_version ? request.target_version : (current_version + 1);
	if (target_version <= current_version) {
		throw InvalidInputException("target_version (%lld) must be greater than current version (%lld)", target_version,
		                            current_version);
	}

	auto res = ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::LIST_VERSIONS_IN_RANGE, target.catalog),
	                                  "Failed to query stored schema versions", target.schema, target.table,
	                                  Value::BIGINT(current_version), Value::BIGINT(target_version));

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
			throw InvalidInputException("Missing stored roll_forward_sql for table '%s.%s.%s' version %lld",
			                            target.catalog, target.schema, target.table, expected_version);
		}
	}

	Value table_def(LogicalType::VARCHAR);
	for (const auto &entry : versions) {
		ExecuteSQLOrThrow(conn, entry.roll_forward_sql,
		                  StringUtil::Format("Failed to execute roll_forward_sql for version %lld", entry.version));
		table_def = FetchTableDefinition(conn, target);
		ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::MARK_VERSION_APPLIED, target.catalog),
		                       "Failed to mark version applied", target.schema, target.table,
		                       Value::BIGINT(entry.version), table_def);
	}

	conn.Commit();

	EvolveResult result;
	result.target = target;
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
	const TableIdentifier target = ResolveTableIdentifier(context, request.target);
	if (request.steps <= 0) {
		throw InvalidInputException("steps must be greater than 0");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	UseCatalog(conn, target.catalog);
	conn.BeginTransaction();

	EnsureMetadataInitialized(conn, target.catalog);

	auto res = ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::LIST_APPLIED_VERSIONS_DESC, target.catalog),
	                                  "Failed to query applied versions", target.schema, target.table);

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
		throw InvalidInputException("No applied versions found for table '%s.%s.%s'", target.catalog, target.schema,
		                            target.table);
	}
	if (static_cast<idx_t>(request.steps) > applied.size()) {
		throw InvalidInputException(
		    "Cannot rollback %lld version(s) for table '%s.%s.%s': only %llu applied version(s) available",
		    request.steps, target.catalog, target.schema, target.table,
		    static_cast<unsigned long long>(applied.size()));
	}

	const int64_t from_version = applied[0].version;
	const int64_t to_version =
	    (static_cast<idx_t>(request.steps) < applied.size()) ? applied[static_cast<idx_t>(request.steps)].version : 0;

	for (int64_t i = 0; i < request.steps; i++) {
		const auto &entry = applied[static_cast<idx_t>(i)];
		ExecuteSQLOrThrow(conn, entry.rollback_sql,
		                  StringUtil::Format("Failed to execute rollback_sql for version %lld", entry.version));
		ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::MARK_VERSION_ROLLED_BACK, target.catalog),
		                       "Failed to mark version rolled back", target.schema, target.table,
		                       Value::BIGINT(entry.version));
	}

	Value table_def = FetchTableDefinition(conn, target);

	conn.Commit();

	RollbackResult result;
	result.target = target;
	result.from_version = from_version;
	result.to_version = to_version;
	result.rolled_back_count = request.steps;
	result.table_definition = std::move(table_def);
	return result;
}

TableVersionInfo SchemaManager::GetTableVersion(ClientContext &context, const TableIdentifier &raw_target) {
	const TableIdentifier target = ResolveTableIdentifier(context, raw_target);

	TableVersionInfo info;
	info.target = target;

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	if (!HasMetadataTable(conn, target.catalog)) {
		return info;
	}

	auto res = ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::GET_TABLE_VERSION_INFO, target.catalog),
	                                  "Failed to query table version info", target.schema, target.table);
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

vector<TableVersionInfo> SchemaManager::ListTableVersions(ClientContext &context, const Value &catalog_filter,
                                                          const Value &schema_filter) {
	if (!schema_filter.IsNull() && IsBlank(schema_filter.GetValue<string>())) {
		throw InvalidInputException("schema_name cannot be empty");
	}

	vector<string> catalogs;
	if (!catalog_filter.IsNull()) {
		catalogs.push_back(ResolveCatalogName(context, catalog_filter.GetValue<string>()));
	} else {
		for (const auto &attached_db : DatabaseManager::Get(context).GetDatabases()) {
			catalogs.push_back(attached_db->GetName().GetIdentifierName());
		}
		std::sort(catalogs.begin(), catalogs.end());
	}

	vector<TableVersionInfo> results;
	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);

	for (const auto &catalog : catalogs) {
		if (!HasMetadataTable(conn, catalog)) {
			continue;
		}
		auto res = ExecutePreparedOrThrow(conn, QualifyMetadataSQL(sql::LIST_ALL_TABLE_VERSIONS, catalog),
		                                  "Failed to list table versions", schema_filter);
		while (auto chunk = res->Fetch()) {
			for (idx_t row = 0; row < chunk->size(); row++) {
				TableVersionInfo info;
				info.target.catalog = catalog;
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
	}
	return results;
}

} // namespace duckdb
