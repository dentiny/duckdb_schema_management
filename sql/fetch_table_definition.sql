SELECT sql
FROM duckdb_tables()
WHERE lower(schema_name) = lower($1) AND lower(table_name) = lower($2)
LIMIT 1;
