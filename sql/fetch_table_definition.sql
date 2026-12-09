SELECT sql
FROM duckdb_tables()
WHERE schema_name = $1 AND table_name = $2
LIMIT 1;
