"""Exercise client-side preparation through DuckDB's C API, without Python packages."""

import argparse
import ctypes
import unittest


class AtomicPrepareTest(unittest.TestCase):
    library_path = None

    @classmethod
    def setUpClass(cls):
        cls.api = ctypes.CDLL(cls.library_path)
        signatures = {
            "duckdb_open": ([ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)], ctypes.c_int),
            "duckdb_close": ([ctypes.POINTER(ctypes.c_void_p)], None),
            "duckdb_connect": ([ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)], ctypes.c_int),
            "duckdb_disconnect": ([ctypes.POINTER(ctypes.c_void_p)], None),
            "duckdb_query": ([ctypes.c_void_p, ctypes.c_char_p, ctypes.c_void_p], ctypes.c_int),
            "duckdb_prepare": (
                [ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)],
                ctypes.c_int,
            ),
            "duckdb_prepare_error": ([ctypes.c_void_p], ctypes.c_char_p),
            "duckdb_execute_prepared": ([ctypes.c_void_p, ctypes.c_void_p], ctypes.c_int),
            "duckdb_destroy_prepare": ([ctypes.POINTER(ctypes.c_void_p)], None),
        }
        for name, (arguments, result) in signatures.items():
            function = getattr(cls.api, name)
            function.argtypes = arguments
            function.restype = result

    def setUp(self):
        self.database = ctypes.c_void_p()
        self.connection = ctypes.c_void_p()
        self.observer = ctypes.c_void_p()
        self.assertEqual(self.api.duckdb_open(None, ctypes.byref(self.database)), 0)
        self.addCleanup(self.api.duckdb_close, ctypes.byref(self.database))
        for connection in (self.connection, self.observer):
            self.assertEqual(self.api.duckdb_connect(self.database, ctypes.byref(connection)), 0)
            self.addCleanup(self.api.duckdb_disconnect, ctypes.byref(connection))
        self.query("LOAD schema_management")

    def query(self, sql, connection=None):
        connection = self.connection if connection is None else connection
        self.assertEqual(self.api.duckdb_query(connection, sql.encode(), None), 0, sql)

    def check_count(self, sql, expected, connection=None):
        self.query(
            f"SELECT CASE WHEN ({sql}) = {expected} THEN true " "ELSE error('unexpected state') END",
            connection,
        )

    def prepare(self, sql):
        prepared = ctypes.c_void_p()
        status = self.api.duckdb_prepare(self.connection, sql.encode(), ctypes.byref(prepared))
        self.addCleanup(self.api.duckdb_destroy_prepare, ctypes.byref(prepared))
        error = self.api.duckdb_prepare_error(prepared)
        self.assertEqual(status, 0, error.decode() if error else sql)
        return prepared

    def test_prepare_has_no_effect_and_execute_runs_once(self):
        prepared = self.prepare(
            "PRAGMA schema_mgmt_apply_sql('memory.main.users', 1, "
            "'CREATE TABLE memory.main.users (id BIGINT); "
            "ALTER TABLE memory.main.users ADD COLUMN name VARCHAR;')"
        )
        self.check_count("SELECT count(*) FROM duckdb_tables() WHERE table_name = 'users'", 0)
        self.check_count("SELECT count(*) FROM duckdb_schemas() WHERE schema_name = 'schema_management'", 0)
        self.assertEqual(self.api.duckdb_execute_prepared(prepared, None), 0)
        self.check_count("SELECT count(*) FROM schema_management.table_versions", 1)
        self.check_count(
            "SELECT current_version FROM schema_management.table_versions " "WHERE table_name = 'memory.main.users'",
            1,
        )
        # Re-executing must run the DDL again (and fail), not replay a cached result.
        self.assertNotEqual(self.api.duckdb_execute_prepared(prepared, None), 0)
        self.check_count("SELECT count(*) FROM schema_management.table_versions", 1)

    def test_prepared_failure_rolls_back_all_statements(self):
        prepared = self.prepare(
            "PRAGMA schema_mgmt_apply_sql('memory.main.failed', 1, "
            "'CREATE TABLE memory.main.failed (id BIGINT); "
            "ALTER TABLE memory.main.failed ADD COLUMN id VARCHAR;')"
        )
        self.assertNotEqual(self.api.duckdb_execute_prepared(prepared, None), 0)
        self.check_count("SELECT count(*) FROM duckdb_tables() WHERE table_name = 'failed'", 0)
        self.check_count("SELECT count(*) FROM duckdb_schemas() WHERE schema_name = 'schema_management'", 0)

    def test_caller_transaction_is_invisible_until_commit(self):
        self.query("CREATE TABLE unrelated (id BIGINT)")
        self.query("BEGIN")
        self.query("INSERT INTO unrelated VALUES (42)")
        self.query(
            "PRAGMA schema_mgmt_apply_sql('memory.main.users', 1, "
            "'CREATE TABLE memory.main.users (id BIGINT); "
            "ALTER TABLE memory.main.users ADD COLUMN name VARCHAR;')"
        )
        self.check_count("SELECT count(*) FROM unrelated", 0, self.observer)
        self.check_count("SELECT count(*) FROM duckdb_tables() WHERE table_name = 'users'", 0, self.observer)
        self.query("COMMIT")
        self.check_count("SELECT count(*) FROM unrelated", 1, self.observer)
        self.check_count("SELECT count(*) FROM schema_management.table_versions", 1, self.observer)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", required=True, help="Path to the built DuckDB shared library")
    arguments, remaining = parser.parse_known_args()
    AtomicPrepareTest.library_path = arguments.library
    unittest.main(argv=[__file__, *remaining])
