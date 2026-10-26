# DuckDB schema management

A DuckDB extension for versioned table migrations. This first milestone proves
atomic execution of migration DDL and version metadata. YAML manifests, history,
checksums, upgrade planning, repeatable apply, and explicit version rollback are
scheduled for later milestones.

## Build and test

Use the pinned DuckDB v2.0.0 submodule. This execution model depends on its
multi-statement PRAGMA expansion; older DuckDB releases are not supported.

```sh
git submodule update --init --recursive
GEN=ninja make reldebug
make test_reldebug
```

The extension has no external library dependencies. Run the native C++ API tests,
built with DuckDB's bundled Catch framework, separately from the SQLLogicTests:

```sh
make test_api_reldebug
```

Linux amd64 CI runs these native API tests after building; the standard test
targets run the SQLLogicTests.

## M1 SQL entry point

```sql
LOAD schema_management;

PRAGMA schema_mgmt_apply_sql(
    'memory.main.users',
    1,
    'CREATE TABLE memory.main.users (id BIGINT);
     ALTER TABLE memory.main.users ADD COLUMN name VARCHAR;'
);

SELECT * FROM memory.schema_management.table_versions;
-- table_name: memory.main.users, current_version: 1
```

The positional arguments are `(fully_qualified_table_name, target_version, sql)`.
Use the actual attached catalog name in place of `memory`. The business schema
must already exist. The extension creates the `schema_management` schema and
`table_versions` table in the target catalog during execution, inside the same
transaction as the migration.

This is a provisional execution interface, not the final YAML API. It accepts
positive version numbers and records the supplied version after successful DDL.
It does not yet enforce an upgrade chain or skip already applied versions.

M1 intentionally supports only plain persistent `CREATE TABLE` and
`ALTER TABLE ADD COLUMN` statements, all explicitly qualified to the selected
table. CTAS, defaults, generated columns, constraints, conditional creation,
conditional table alteration or column addition, table renames, temporary tables, management-table
targets, non-native catalogs, transaction-control statements, and other SQL
statement kinds are rejected before execution.

## Transaction behavior

- In autocommit mode, the whole PRAGMA invocation commits or rolls back together.
  This includes initialization of the metadata schema and table.
- Inside an explicit transaction, the migration joins the caller's transaction.
  It never commits caller work. The caller chooses `COMMIT` or `ROLLBACK`.
- If execution fails inside an explicit transaction, DuckDB invalidates that
  transaction; the caller must roll it back. Earlier caller writes in that
  transaction are consequently rolled back too. There is no savepoint recovery.
- All writes must belong to one native DuckDB catalog. Work already performed in
  another catalog within the caller transaction can cause DuckDB to reject the
  migration, following its usual single-writable-catalog rule.

The client API can prepare this PRAGMA without executing any migration SQL; it expands
again on execution. SQL `PREPARE ... AS PRAGMA ...` and `EXPLAIN PRAGMA ...` are
rejected by DuckDB without writes. Use a direct PRAGMA invocation or the
client preparation API. A later milestone will provide a read-only plan function.

See [the execution note](docs/atomic_execution.md) for the implementation contract
and [milestone 1](https://github.com/dentiny/duckdb_schema_management/issues/1) for
the delivery criteria.
