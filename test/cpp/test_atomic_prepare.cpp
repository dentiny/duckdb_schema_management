#define CATCH_CONFIG_MAIN
#include "catch.hpp"

#include "duckdb.hpp"

using namespace duckdb;

namespace {

void CheckSuccess(QueryResult &result) {
	if (result.HasError()) {
		FAIL(result.GetError());
	}
}

int64_t Scalar(Connection &connection, const string &sql) {
	auto result = connection.Query(sql);
	CheckSuccess(*result);
	auto chunk = result->Fetch();
	REQUIRE(chunk);
	REQUIRE(chunk->size() == 1);
	return chunk->GetValue(0, 0).GetValue<int64_t>();
}

struct DatabaseFixture {
	DuckDB database {nullptr};
	Connection connection {database};
	Connection observer {database};

	DatabaseFixture() {
		CheckSuccess(*connection.Query("LOAD schema_management"));
	}
};

} // namespace

TEST_CASE_METHOD(DatabaseFixture, "Preparing a migration does not write and each execution runs once",
                 "[schema_management][prepare]") {
	auto prepared = connection.Prepare(
	    "PRAGMA schema_mgmt_apply_sql('memory.main.users', 1, "
	    "'CREATE TABLE memory.main.users (id BIGINT); ALTER TABLE memory.main.users ADD COLUMN name VARCHAR;')");
	REQUIRE(!prepared->HasError());
	CHECK(Scalar(connection, "SELECT count(*) FROM duckdb_tables() WHERE table_name = 'users'") == 0);
	CHECK(Scalar(connection, "SELECT count(*) FROM duckdb_schemas() WHERE schema_name = 'schema_management'") == 0);

	CheckSuccess(*prepared->Execute());
	CHECK(Scalar(connection, "SELECT count(*) FROM schema_management.table_versions") == 1);
	CHECK(Scalar(connection, "SELECT current_version FROM schema_management.table_versions "
	                         "WHERE table_name = 'memory.main.users'") == 1);

	// Executing again must run the DDL again, rather than replay a cached result.
	CHECK(prepared->Execute()->HasError());
	CHECK(Scalar(connection, "SELECT count(*) FROM schema_management.table_versions") == 1);
}

TEST_CASE_METHOD(DatabaseFixture, "A failed prepared migration rolls back all statements",
                 "[schema_management][prepare]") {
	auto prepared = connection.Prepare(
	    "PRAGMA schema_mgmt_apply_sql('memory.main.failed', 1, "
	    "'CREATE TABLE memory.main.failed (id BIGINT); ALTER TABLE memory.main.failed ADD COLUMN id VARCHAR;')");
	REQUIRE(!prepared->HasError());
	CHECK(prepared->Execute()->HasError());
	CHECK(Scalar(connection, "SELECT count(*) FROM duckdb_tables() WHERE table_name = 'failed'") == 0);
	CHECK(Scalar(connection, "SELECT count(*) FROM duckdb_schemas() WHERE schema_name = 'schema_management'") == 0);
}

TEST_CASE_METHOD(DatabaseFixture, "Migration changes remain invisible until the caller commits",
                 "[schema_management][transaction]") {
	CheckSuccess(*connection.Query("CREATE TABLE unrelated (id BIGINT)"));
	CheckSuccess(*connection.Query("BEGIN"));
	CheckSuccess(*connection.Query("INSERT INTO unrelated VALUES (42)"));
	CheckSuccess(*connection.Query(
	    "PRAGMA schema_mgmt_apply_sql('memory.main.users', 1, "
	    "'CREATE TABLE memory.main.users (id BIGINT); ALTER TABLE memory.main.users ADD COLUMN name VARCHAR;')"));
	CHECK(Scalar(observer, "SELECT count(*) FROM unrelated") == 0);
	CHECK(Scalar(observer, "SELECT count(*) FROM duckdb_tables() WHERE table_name = 'users'") == 0);
	CHECK(Scalar(observer, "SELECT count(*) FROM duckdb_schemas() WHERE schema_name = 'schema_management'") == 0);

	CheckSuccess(*connection.Query("COMMIT"));
	CHECK(Scalar(observer, "SELECT count(*) FROM unrelated") == 1);
	CHECK(Scalar(observer, "SELECT count(*) FROM schema_management.table_versions") == 1);
}
