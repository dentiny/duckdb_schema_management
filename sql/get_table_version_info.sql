WITH summary AS (
    SELECT
        COALESCE(MAX(version) FILTER (WHERE status = 'APPLIED'), 0) AS current_version,
        COALESCE(MAX(version), 0) AS latest_stored_version
    FROM {CATALOG}._duck_schema.table_versions
    WHERE target_schema = $1 AND target_table = $2
)
SELECT
    s.current_version,
    s.latest_stored_version,
    v.table_definition,
    v.description,
    v.applied_at
FROM summary s
LEFT JOIN {CATALOG}._duck_schema.table_versions v
    ON v.target_schema = $1
    AND v.target_table = $2
    AND v.version = s.current_version
    AND v.status = 'APPLIED';
