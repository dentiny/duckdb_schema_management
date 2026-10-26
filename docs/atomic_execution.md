# Atomic execution in M1

## Execution hooks

`ExtensionLoader::RegisterFunction` registers a `PragmaFunction::PragmaCall` with
a `pragma_query_t` callback. `schema_mgmt_apply_sql` parses and checks the arguments
and migration statements, then returns a SQL string containing registry creation,
the migration DDL, and a version upsert. The callback performs no writes, runs no
nested queries, and opens no connection.

DuckDB v2.0.0's `StatementPreprocessor::TryReparsePragma` parses that returned SQL
into a statement list. `StatementPreprocessor::ExpandStatement` and the
`ClientContext` execution pipeline execute that list as one user query in one
transaction. Later statements are bound only after earlier statements have run,
so an `ALTER TABLE` can reference the table created in the same invocation.
The expansion must not contain `BEGIN`, `COMMIT`, or `ROLLBACK`.

This differs from sending multiple independent semicolon-separated user
statements. Atomicity comes from the single expanded PRAGMA submission, rather
than from the returned SQL merely containing semicolons.

## Connection and transaction ownership

Execution stays on the caller's connection, retaining its attached catalogs,
permissions, and transaction. There is no internal second connection and no
reentrant `ClientContext::Query` call under the caller's context lock.

The extension does not own transaction boundaries. With autocommit, DuckDB starts
and finishes the transaction. With an existing explicit transaction, the engine
uses it and leaves the final commit/rollback to the caller. A failure after an
expanded statement wrote invalidates the explicit transaction; recovery requires
rolling back that whole caller transaction.

Preparation and explanation do not write. Client-side preparation through the
client API expands the PRAGMA for validation and retains the original statement;
executing it expands it again and runs its statements. SQL PREPARE rejects PRAGMA
at parsing; EXPLAIN binds its nested PRAGMA without expansion and rejects this query-only PRAGMA. This
is a documented limitation of the M1 entry point, rather than a preview feature.

## Supported scope

The SQL is parsed before constructing the expansion, with every DDL target checked
against the explicit `catalog.schema.table` argument using DuckDB's qualified
identifier parser. Column expressions, CTAS, and other statement kinds are
excluded to keep the proof within transactional table DDL. Raw SQL is separated
from the generated metadata upsert by a newline and semicolon, so a trailing line
comment cannot consume the metadata update. Identifiers and metadata values are
quoted using DuckDB's SQL rendering helpers.

The registry is deliberately minimal: a canonical table-name key and its current
positive version. It is not the final registry schema. This milestone does not
implement checksums, history, schema adoption, concurrency coordination, or
version-chain validation. Those belong to the subsequent milestones.

## Verification

The SQLLogicTests cover successful multi-DDL application, failure at the second
DDL, failure at the version upsert, rollback of first-use registry initialization,
preservation of existing data/version, quoted identifiers, caller commit and
rollback, invalidated explicit transactions, unsupported input, and read-only
planning behavior.

The native C++ API tests cover side-effect-free preparation,
exactly-once execution per invocation, a failed prepared migration, and visibility
from a second connection before and after the caller commits. These use DuckDB's
bundled Catch framework and run with the `test_api_release`, `test_api_debug`, or
`test_api_reldebug` Makefile targets. Linux amd64 CI runs the release target after
building.
