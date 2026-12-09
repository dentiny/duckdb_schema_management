PROJ_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

# Configuration of extension
EXT_NAME=duck_schema
EXT_CONFIG=${PROJ_DIR}extension_config.cmake

# Include the Makefile from extension-ci-tools
include extension-ci-tools/makefiles/duckdb_extension.Makefile

format-all:
	find src/ -iname '*.hpp' -o -iname '*.cpp' | xargs clang-format --sort-includes=0 -style=file -i
	cmake-format -i CMakeLists.txt

.PHONY: format-all
