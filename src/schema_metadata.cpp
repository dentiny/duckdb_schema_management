#include "schema_metadata.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/main/database.hpp"
#include "duckdb/transaction/meta_transaction.hpp"

namespace duckdb {

namespace {

void ExecuteOrThrow(Connection &conn, const string &sql) {
	auto res = conn.Query(sql);
	if (res->HasError()) {
		throw InvalidInputException("duck_schema metadata initialization failed: %s", res->GetError());
	}
}

} // namespace

void EnsureMetadataInitialized(Connection &conn) {
	const string create_schema_sql = string("CREATE SCHEMA IF NOT EXISTS ") + DUCK_SCHEMA_METADATA_SCHEMA + ";";
	ExecuteOrThrow(conn, create_schema_sql);

	const string create_table_sql = string("CREATE TABLE IF NOT EXISTS ") + DUCK_SCHEMA_METADATA_SCHEMA + "." +
	                                DUCK_SCHEMA_VERSIONS_TABLE +
	                                " ("
	                                "target_schema VARCHAR NOT NULL, "
	                                "target_table VARCHAR NOT NULL, "
	                                "version BIGINT NOT NULL, "
	                                "roll_forward_sql VARCHAR NOT NULL, "
	                                "rollback_sql VARCHAR NOT NULL, "
	                                "roll_forward_source VARCHAR, "
	                                "rollback_source VARCHAR, "
	                                "table_definition VARCHAR, "
	                                "status VARCHAR NOT NULL, "
	                                "description VARCHAR, "
	                                "applied_at TIMESTAMP NOT NULL, "
	                                "rolled_back_at TIMESTAMP, "
	                                "PRIMARY KEY (target_schema, target_table, version)"
	                                ");";
	ExecuteOrThrow(conn, create_table_sql);
}

void EnsureMetadataInitialized(ClientContext &context) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("duck_schema_init cannot be called inside an explicit transaction");
	}

	auto &db = DatabaseInstance::GetDatabase(context);
	Connection conn(db);
	ExecuteOrThrow(conn, "BEGIN TRANSACTION;");
	try {
		EnsureMetadataInitialized(conn);
		ExecuteOrThrow(conn, "COMMIT;");
	} catch (...) {
		conn.Query("ROLLBACK;");
		throw;
	}
}

} // namespace duckdb
