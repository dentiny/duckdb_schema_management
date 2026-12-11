CREATE SCHEMA IF NOT EXISTS {CATALOG}._duck_schema;

CREATE TABLE IF NOT EXISTS {CATALOG}._duck_schema.table_versions (
    target_schema VARCHAR NOT NULL,
    target_table VARCHAR NOT NULL,
    version BIGINT NOT NULL,
    roll_forward_sql VARCHAR NOT NULL,
    rollback_sql VARCHAR NOT NULL,
    roll_forward_source VARCHAR,
    rollback_source VARCHAR,
    table_definition VARCHAR,
    status VARCHAR NOT NULL,
    description VARCHAR,
    applied_at TIMESTAMP NOT NULL,
    rolled_back_at TIMESTAMP,
    PRIMARY KEY (target_schema, target_table, version)
);
