INSERT INTO {CATALOG}._duck_schema.table_versions (
    target_schema,
    target_table,
    version,
    roll_forward_sql,
    rollback_sql,
    roll_forward_source,
    rollback_source,
    table_definition,
    status,
    description,
    applied_at,
    rolled_back_at
)
VALUES ($1, $2, $3, $4, $5, $6, $7, $8, 'APPLIED', $9, CURRENT_TIMESTAMP, NULL);
