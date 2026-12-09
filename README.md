# duck_schema

A DuckDB extension for managing per-table schema evolution with versioned roll-forward and rollback SQL stored in a dedicated `_duck_schema` metadata schema.

## Building

Initialize submodules (if not cloned with `--recurse-submodules`):

```sh
git submodule update --init --recursive
```

Build the extension:

```sh
GEN=ninja make
```

The main binaries built are:
- `./build/release/duckdb` — DuckDB shell with `duck_schema` pre-loaded
- `./build/release/test/unittest` — DuckDB test runner
- `./build/release/extension/duck_schema/duck_schema.duckdb_extension` — loadable extension binary

## Running Tests

```sh
GEN=ninja make test
```

## Usage

```sql
-- Initialize the dedicated _duck_schema.table_versions metadata table
CALL duck_schema_init();
```
