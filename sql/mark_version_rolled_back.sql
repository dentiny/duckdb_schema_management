UPDATE {CATALOG}._duck_schema.table_versions
SET status = 'ROLLED_BACK', rolled_back_at = CURRENT_TIMESTAMP
WHERE target_schema = $1 AND target_table = $2 AND version = $3;
