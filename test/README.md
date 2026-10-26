# Testing this extension
The `sql` directory contains SQLLogicTests for migration atomicity, explicit
transactions, and validation. The `api` directory contains Python standard-library
tests for client preparation and transaction visibility through DuckDB's C API.

The root makefile contains targets to build and run all of these tests. To run the SQLLogicTests:
```bash
make test
```
or 
```bash
make test_reldebug
```

See the root README for the C API test command.
