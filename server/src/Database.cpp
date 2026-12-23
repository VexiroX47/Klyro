#include "Database.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace
{
void CheckSqlite(sqlite3* handle, int result, const char* operation)
{
    if (result != SQLITE_OK)
        throw std::runtime_error(std::string(operation) + ": " +
                                 (handle ? sqlite3_errmsg(handle) : "SQLite initialization failed"));
}

void BindValue(sqlite3* handle, sqlite3_stmt* statement, int index, const SqlValue& value)
{
    const int result = std::visit(
        [statement, index](const auto& item) -> int
        {
            using Value = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<Value, std::nullptr_t>)
                return sqlite3_bind_null(statement, index);
            else if constexpr (std::is_same_v<Value, std::int64_t>)
                return sqlite3_bind_int64(statement, index, item);
            else if constexpr (std::is_same_v<Value, double>)
                return sqlite3_bind_double(statement, index, item);
            else
                return sqlite3_bind_text(statement, index, item.c_str(),
                                         static_cast<int>(item.size()), SQLITE_TRANSIENT);
        },
        value);
    CheckSqlite(handle, result, "Could not bind database parameter");
}

nlohmann::json ReadRow(sqlite3_stmt* statement)
{
    nlohmann::json row = nlohmann::json::object();
    const int columns = sqlite3_column_count(statement);
    for (int index = 0; index < columns; ++index)
    {
        const char* name = sqlite3_column_name(statement, index);
        switch (sqlite3_column_type(statement, index))
        {
        case SQLITE_INTEGER:
            row[name] = sqlite3_column_int64(statement, index);
            break;
        case SQLITE_FLOAT:
            row[name] = sqlite3_column_double(statement, index);
            break;
        case SQLITE_TEXT:
            row[name] = reinterpret_cast<const char*>(sqlite3_column_text(statement, index));
            break;
        case SQLITE_NULL:
            row[name] = nullptr;
            break;
        default:
            row[name] = nullptr;
            break;
        }
    }
    return row;
}

bool HasColumn(sqlite3* handle, const std::string& table, const std::string& column)
{
    sqlite3_stmt* statement = nullptr;
    const std::string query = "PRAGMA table_info(" + table + ")";
    CheckSqlite(handle, sqlite3_prepare_v2(handle, query.c_str(), -1, &statement, nullptr),
                "Could not inspect database schema");
    bool found = false;
    int result = SQLITE_OK;
    while ((result = sqlite3_step(statement)) == SQLITE_ROW)
    {
        const auto* name = reinterpret_cast<const char*>(sqlite3_column_text(statement, 1));
        if (name && column == name)
            found = true;
    }
    CheckSqlite(handle, result == SQLITE_DONE ? SQLITE_OK : result,
                "Could not inspect database schema");
    sqlite3_finalize(statement);
    return found;
}
}

Database::Database(const std::filesystem::path& path)
{
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path());
    CheckSqlite(nullptr,
                sqlite3_open_v2(path.string().c_str(), &m_Handle,
                                SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                                nullptr),
                "Could not open database");
    sqlite3_busy_timeout(m_Handle, 5000);
    Exec("PRAGMA foreign_keys = ON");
    Exec("PRAGMA journal_mode = WAL");
    Exec("PRAGMA synchronous = NORMAL");
}

Database::~Database()
{
    if (m_Handle)
        sqlite3_close(m_Handle);
}

void Database::Exec(const std::string& sql)
{
    char* error = nullptr;
    const int result = sqlite3_exec(m_Handle, sql.c_str(), nullptr, nullptr, &error);
    if (result != SQLITE_OK)
    {
        const std::string message = error ? error : sqlite3_errmsg(m_Handle);
        sqlite3_free(error);
        throw std::runtime_error("Database command failed: " + message);
    }
}

nlohmann::json Database::RowsBound(const std::string& sql, const std::vector<SqlValue>& values)
{
    sqlite3_stmt* statement = nullptr;
    CheckSqlite(m_Handle,
                sqlite3_prepare_v2(m_Handle, sql.c_str(), -1, &statement, nullptr),
                "Could not prepare database query");
    try
    {
        for (size_t index = 0; index < values.size(); ++index)
            BindValue(m_Handle, statement, static_cast<int>(index + 1), values[index]);

        nlohmann::json rows = nlohmann::json::array();
        int result = SQLITE_OK;
        while ((result = sqlite3_step(statement)) == SQLITE_ROW)
            rows.push_back(ReadRow(statement));
        CheckSqlite(m_Handle, result == SQLITE_DONE ? SQLITE_OK : result,
                    "Could not execute database query");
        sqlite3_finalize(statement);
        return rows;
    }
    catch (...)
    {
        sqlite3_finalize(statement);
        throw;
    }
}

nlohmann::json Database::OneBound(const std::string& sql, const std::vector<SqlValue>& values)
{
    const nlohmann::json rows = RowsBound(sql, values);
    return rows.empty() ? nlohmann::json(nullptr) : rows.front();
}

int Database::Changes() const
{
    return sqlite3_changes(m_Handle);
}

std::int64_t Database::LastInsertId() const
{
    return sqlite3_last_insert_rowid(m_Handle);
}

void Database::Migrate(const std::filesystem::path& directory)
{
    Exec("CREATE TABLE IF NOT EXISTS schema_migrations "
         "(version TEXT PRIMARY KEY, applied_at TEXT NOT NULL)");

    std::vector<std::filesystem::path> migrations;
    if (!std::filesystem::exists(directory))
        throw std::runtime_error("Migration directory does not exist: " + directory.string());
    for (const auto& entry : std::filesystem::directory_iterator(directory))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".sql")
            migrations.push_back(entry.path());
    }
    std::sort(migrations.begin(), migrations.end());

    for (const auto& migration : migrations)
    {
        const std::string version = migration.filename().string();
        if (!One("SELECT version FROM schema_migrations WHERE version = ?", version).is_null())
            continue;

        std::ifstream file(migration, std::ios::binary);
        if (!file)
            throw std::runtime_error("Could not read migration: " + migration.string());
        std::string sql((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
        if (version == "0002_user_avatar_color.sql" &&
            HasColumn(m_Handle, "users", "avatar_color"))
            sql.clear();
        if (version == "0008_game_discovery.sql" &&
            HasColumn(m_Handle, "games", "is_featured"))
        {
            const std::string addColumn =
                "ALTER TABLE games ADD COLUMN is_featured INTEGER NOT NULL DEFAULT 0;";
            const auto position = sql.find(addColumn);
            if (position != std::string::npos)
                sql.erase(position, addColumn.size());
        }
        try
        {
            Exec("BEGIN IMMEDIATE");
            Exec(sql);
            Execute("INSERT INTO schema_migrations(version, applied_at) VALUES(?, datetime('now'))",
                    version);
            Exec("COMMIT");
        }
        catch (...)
        {
            try { Exec("ROLLBACK"); } catch (...) {}
            throw;
        }
    }
}
