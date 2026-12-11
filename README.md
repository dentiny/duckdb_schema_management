# duck_schema

A DuckDB extension for managing per-table schema evolution with versioned roll-forward and rollback SQL stored in a dedicated `_duck_schema.table_versions` metadata table.

## Features

- **Per-table versioned migrations**: Each `(catalog_name, schema_name, table_name)` maintains an independent version history (`1, 2, 3, ...`).
- **Portable per-database metadata**: Metadata is stored in `<catalog>._duck_schema.table_versions` inside each target database, preserving history across `DETACH` / `ATTACH` aliases and enabling single-transaction atomicity per database.
- **Atomic execution**: Each evolve, replay, or rollback runs inside a single transaction—any SQL error leaves both the target table and metadata untouched.
- **Inline SQL & SQL file inputs**: Pass SQL strings, `.sql` file paths, or mix both; file contents are persisted in `_duck_schema.table_versions` so rollbacks remain self-contained.
- **Non-destructive rollback & replay**: Rolling back marks versions as `ROLLED_BACK` while preserving their SQL for replay. Supplying new SQL after a rollback truncates any previously rolled-back future versions.
- **DDL snapshots**: Captures the resulting `CREATE TABLE ...` definition from `duckdb_tables()` on every version.

## Metadata Table

All schema evolution history is automatically stored per target database in `<catalog>._duck_schema.table_versions`:

| Column | Type | Description |
|---|---|---|
| `target_schema` | `VARCHAR` | Target table schema (default `'main'`) |
| `target_table` | `VARCHAR` | Target table name |
| `version` | `BIGINT` | Monotonically increasing version number per table |
| `roll_forward_sql` | `VARCHAR` | Up-migration SQL |
| `rollback_sql` | `VARCHAR` | Down-migration SQL |
| `roll_forward_source` | `VARCHAR` | Source file path if loaded from file, else `NULL` |
| `rollback_source` | `VARCHAR` | Source file path if loaded from file, else `NULL` |
| `table_definition` | `VARCHAR` | Captured `CREATE TABLE` DDL snapshot after applying this version |
| `status` | `VARCHAR` | `'APPLIED'` or `'ROLLED_BACK'` |
| `description` | `VARCHAR` | Optional version description |
| `applied_at` | `TIMESTAMP` | Timestamp when applied |
| `rolled_back_at` | `TIMESTAMP` | Timestamp when rolled back (`NULL` if active) |

## Functions & Usage

### 1. Evolve Forward by One Version (Inline SQL)

```sql
-- v0 -> v1
CALL duck_schema_evolve(
    'users',
    'CREATE TABLE users (id INTEGER, name VARCHAR);',
    'DROP TABLE users;',
    description := 'create users table'
);

-- v1 -> v2 (optional schema_name := 'main')
CALL duck_schema_evolve(
    'users',
    'ALTER TABLE users ADD COLUMN email VARCHAR;',
    'ALTER TABLE users DROP COLUMN email;'
);
```

### 2. Evolve Forward from SQL Files

```sql
-- Positional file shorthand
CALL duck_schema_evolve_file(
    'users',
    'migrations/v1_up.sql',
    'migrations/v1_down.sql'
);

-- Named parameters: mix files and inline SQL freely
CALL duck_schema_evolve(
    'users',
    roll_forward_file := 'migrations/v2_up.sql',
    rollback_sql      := 'ALTER TABLE users DROP COLUMN email;'
);
```

### 3. Rollback N Versions

```sql
-- Rollback 1 version (default)
CALL duck_schema_rollback('users');

-- Rollback N versions (e.g. v3 -> v1)
CALL duck_schema_rollback('users', 2);
```

Rolled-back versions remain stored in `_duck_schema.table_versions` with `status = 'ROLLED_BACK'` and their SQL intact.

### 4. Replay Stored Versions

```sql
-- Replay next stored version (cur_version -> cur_version + 1)
CALL duck_schema_evolve('users');

-- Replay all stored versions up to target_version (requires all intermediate versions to exist)
CALL duck_schema_evolve('users', 3);
```

### 5. Check Current & Latest Version

```sql
-- Check a specific table's version (defaults: active catalog, schema_name := 'main')
SELECT * FROM duck_schema_version('users');
CALL duck_schema_version('events', catalog_name := 'db1', schema_name := 'analytics');

-- List latest version info for all tracked tables across attached databases (optionally filtered by catalog_name / schema_name)
SELECT * FROM duck_schema_version();
SELECT * FROM duck_schema_version(catalog_name := 'db1', schema_name := 'main');
```

Returns `target_catalog`, `target_schema`, `target_table`, `current_version` (highest `APPLIED` version, or `0`), `latest_stored_version` (highest stored version including `ROLLED_BACK` versions, or `0`), `table_definition`, `description`, and `applied_at`.

### 6. Inspect Full History

Query `_duck_schema.table_versions` directly with standard SQL:

```sql
SELECT version, status, table_definition, applied_at, rolled_back_at
FROM _duck_schema.table_versions
WHERE target_schema = 'main' AND target_table = 'users'
ORDER BY version;
```
