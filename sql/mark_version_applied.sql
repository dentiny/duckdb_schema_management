UPDATE {CATALOG}._duck_schema.table_versions
SET status = 'APPLIED', table_definition = $4, applied_at = CURRENT_TIMESTAMP, rolled_back_at = NULL
WHERE target_schema = $1 AND target_table = $2 AND version = $3;
