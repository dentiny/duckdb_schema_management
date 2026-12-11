SELECT sql
FROM duckdb_tables()
WHERE lower(database_name) = lower($1) AND lower(schema_name) = lower($2) AND lower(table_name) = lower($3)
LIMIT 1;
