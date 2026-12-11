SELECT COALESCE(MAX(version), 0)
FROM {CATALOG}._duck_schema.table_versions
WHERE target_schema = $1 AND target_table = $2 AND status = 'APPLIED';
