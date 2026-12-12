WITH summary AS (
    SELECT
        target_schema,
        target_table,
        COALESCE(MAX(version) FILTER (WHERE status = 'APPLIED'), 0) AS current_version,
        COALESCE(MAX(version), 0) AS latest_stored_version
    FROM {CATALOG}._duck_schema.table_versions
    WHERE $1 IS NULL OR target_schema = $1
    GROUP BY target_schema, target_table
)
SELECT
    s.target_schema,
    s.target_table,
    s.current_version,
    s.latest_stored_version,
    v.table_definition,
    v.description,
    v.applied_at
FROM summary s
LEFT JOIN {CATALOG}._duck_schema.table_versions v
    ON v.target_schema = s.target_schema
    AND v.target_table = s.target_table
    AND v.version = s.current_version
    AND v.status = 'APPLIED'
ORDER BY s.target_schema, s.target_table;
