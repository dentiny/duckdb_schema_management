PROJ_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

# Configuration of extension
EXT_NAME=schema_management
EXT_CONFIG=${PROJ_DIR}extension_config.cmake

# Include the Makefile from extension-ci-tools
include extension-ci-tools/makefiles/duckdb_extension.Makefile

.PHONY: test_api_release test_api_debug test_api_reldebug
test_api_release:
	./build/release/extension/schema_management/schema_management_api_tests

test_api_debug:
	./build/debug/extension/schema_management/schema_management_api_tests

test_api_reldebug:
	./build/reldebug/extension/schema_management/schema_management_api_tests
