SELECT version, roll_forward_sql
FROM {CATALOG}._duck_schema.table_versions
WHERE target_schema = $1 AND target_table = $2 AND version > $3 AND version <= $4
ORDER BY version ASC;
