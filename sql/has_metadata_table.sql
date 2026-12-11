SELECT 1
FROM duckdb_tables()
WHERE lower(database_name) = lower($1)
  AND lower(schema_name) = '_duck_schema'
  AND lower(table_name) = 'table_versions'
LIMIT 1;
