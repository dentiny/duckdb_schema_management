#define DUCKDB_EXTENSION_MAIN

#include "schema_management_extension.hpp"

#include "duckdb/catalog/catalog.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/function/pragma_function.hpp"
#include "duckdb/parser/parser.hpp"
#include "duckdb/parser/parsed_data/alter_table_info.hpp"
#include "duckdb/parser/parsed_data/create_table_info.hpp"
#include "duckdb/parser/qualified_name.hpp"
#include "duckdb/parser/statement/alter_statement.hpp"
#include "duckdb/parser/statement/create_statement.hpp"

namespace duckdb {
namespace {

void CheckColumn(const ColumnDefinition &column) {
	if (column.HasDefaultValue() || column.Generated()) {
		throw InvalidInputException("schema_mgmt_apply_sql: defaults and generated columns are not supported by M1");
	}
}

void CheckMigration(ClientContext &context, const QualifiedName &target, const string &sql) {
	Parser parser(context);
	parser.ParseQuery(sql);
	if (parser.statements.empty()) {
		throw InvalidInputException("schema_mgmt_apply_sql: migration SQL must not be empty");
	}
	for (auto &statement : parser.statements) {
		QualifiedName name;
		if (statement->type == StatementType::CREATE_STATEMENT) {
			auto &info = *statement->Cast<CreateStatement>().info;
			if (info.type != CatalogType::TABLE_ENTRY) {
				throw InvalidInputException(
				    "schema_mgmt_apply_sql: only CREATE TABLE and ALTER TABLE ADD COLUMN are supported");
			}
			auto &table = info.Cast<CreateTableInfo>();
			if (table.temporary || table.query || !table.constraints.empty() || !table.options.empty() ||
			    !table.partition_keys.empty() || !table.sort_keys.empty() ||
			    table.on_conflict != OnCreateConflict::ERROR_ON_CONFLICT) {
				throw InvalidInputException(
				    "schema_mgmt_apply_sql: only plain, persistent CREATE TABLE is supported by M1");
			}
			for (auto &column : table.columns.Logical()) {
				CheckColumn(column);
			}
			name = table.GetQualifiedName();
		} else if (statement->type == StatementType::ALTER_STATEMENT) {
			auto &info = *statement->Cast<AlterStatement>().info;
			if (info.type != AlterType::ALTER_TABLE ||
			    info.Cast<AlterTableInfo>().alter_table_type != AlterTableType::ADD_COLUMN) {
				throw InvalidInputException("schema_mgmt_apply_sql: only ALTER TABLE ADD COLUMN is supported by M1");
			}
			auto &add = info.Cast<AddColumnInfo>();
			if (add.if_not_found != OnEntryNotFound::THROW_EXCEPTION || add.if_column_not_exists ||
			    add.add_column_constraints.add_not_null || add.add_column_constraints.add_unique) {
				throw InvalidInputException(
				    "schema_mgmt_apply_sql: conditional or constrained ADD COLUMN is not supported by M1");
			}
			CheckColumn(add.new_column);
			name = info.GetQualifiedName();
		} else {
			throw InvalidInputException(
			    "schema_mgmt_apply_sql: only CREATE TABLE and ALTER TABLE ADD COLUMN are supported");
		}
		if (name != target) {
			throw InvalidInputException("schema_mgmt_apply_sql: every statement must explicitly target %s",
			                            target.ToString());
		}
	}
}

string ApplySQL(ClientContext &context, const FunctionParameters &parameters) {
	for (auto &value : parameters.values) {
		if (value.IsNull()) {
			throw InvalidInputException("schema_mgmt_apply_sql: arguments must not be NULL");
		}
	}
	auto target = QualifiedName::Parse(StringValue::Get(parameters.values[0]));
	if (target.Path().size() != 3 || target.Catalog().empty() || target.Schema().empty() || target.Name().empty()) {
		throw InvalidInputException("schema_mgmt_apply_sql: table name must have catalog.schema.table qualification");
	}
	if (target.Catalog() == Identifier::TempCatalog() || target.Schema() == "schema_management") {
		throw InvalidInputException(
		    "schema_mgmt_apply_sql: temporary and management tables cannot be migration targets");
	}
	if (Catalog::GetCatalog(context, target.Catalog()).GetCatalogType() != "duckdb") {
		throw InvalidInputException("schema_mgmt_apply_sql: only native DuckDB catalogs are supported");
	}
	auto version = BigIntValue::Get(parameters.values[1]);
	if (version <= 0) {
		throw InvalidInputException("schema_mgmt_apply_sql: target version must be positive");
	}
	auto &sql = StringValue::Get(parameters.values[2]);
	CheckMigration(context, target, sql);

	auto registry = QualifiedName(target.Catalog(), "schema_management", "table_versions");
	auto key = QualifiedName(Identifier(StringUtil::Lower(target.Catalog().GetIdentifierName())),
	                         Identifier(StringUtil::Lower(target.Schema().GetIdentifierName())),
	                         Identifier(StringUtil::Lower(target.Name().GetIdentifierName())));

	// DuckDB executes the expanded statements as one query in the caller's transaction.
	// This callback only parses and constructs SQL: preparing the pragma must never write.
	return "CREATE SCHEMA IF NOT EXISTS " + registry.Parent().ToString() + ";\n" + "CREATE TABLE IF NOT EXISTS " +
	       registry.ToString() +
	       " (table_name VARCHAR PRIMARY KEY, current_version BIGINT NOT NULL CHECK (current_version > 0));\n" + sql +
	       "\n;\nINSERT INTO " + registry.ToString() + " VALUES (" + Value(key.ToString()).ToSQLString() + ", " +
	       std::to_string(version) +
	       ") ON CONFLICT (table_name) DO UPDATE SET current_version = excluded.current_version;";
}

void LoadInternal(ExtensionLoader &loader) {
	loader.RegisterFunction(PragmaFunction::PragmaCall(
	    "schema_mgmt_apply_sql", ApplySQL, {LogicalType::VARCHAR, LogicalType::BIGINT, LogicalType::VARCHAR}));
}

} // namespace

void SchemaManagementExtension::Load(ExtensionLoader &loader) {
	LoadInternal(loader);
}

std::string SchemaManagementExtension::Name() {
	return "schema_management";
}

std::string SchemaManagementExtension::Version() const {
#ifdef EXT_VERSION_SCHEMA_MANAGEMENT
	return EXT_VERSION_SCHEMA_MANAGEMENT;
#else
	return "";
#endif
}

} // namespace duckdb

extern "C" {

DUCKDB_CPP_EXTENSION_ENTRY(schema_management, loader) {
	duckdb::LoadInternal(loader);
}
}
