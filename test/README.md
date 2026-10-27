# Testing this extension
All extension tests are SQLLogicTests in the `sql` directory. Three focused files
cover atomic commit/rollback, caller transactions with connection isolation, and
validation/planning without writes.

The root makefile contains targets to build and run all of these tests. To run the SQLLogicTests:
```bash
make test
```
or 
```bash
make test_reldebug
```

The standard CI test jobs run the same SQL tests without an additional API test
program. SQL PREPARE and EXPLAIN rejection tests verify that they cause no writes;
the successful client API preparation path is outside the SQL test suite.
