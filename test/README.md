# Testing this extension
The `sql` directory contains SQLLogicTests for migration atomicity, explicit
transactions, and validation. The `cpp` directory contains native Catch tests for
client preparation and transaction visibility through DuckDB's C++ API.

The root makefile contains targets to build and run all of these tests. To run the SQLLogicTests:
```bash
make test
```
or 
```bash
make test_reldebug
```

Use `make test_api_reldebug` to run the native API tests against a reldebug build.
Linux amd64 CI runs the equivalent release test target after building.
