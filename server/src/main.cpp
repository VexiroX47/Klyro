#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <openssl/rand.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/crypto.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using json = nlohmann::json;

namespace {

std::mutex database_mutex;
sqlite3* db = nullptr;

std::string iso_time(std::chrono::system_clock::time_point value) {
    const auto whole_seconds =
        std::chrono::duration_cast<std::chrono::seconds>(value.time_since_epoch());
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            value.time_since_epoch() - whole_seconds);
    const auto time = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::time_point(whole_seconds));
    std::tm tm{};
    gmtime_r(&time, &tm);
    std::ostringstream out;
    out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S") << '.'
        << std::setw(3) << std::setfill('0') << milliseconds.count() << 'Z';
    return out.str();
}

std::string now_iso() {
    return iso_time(std::chrono::system_clock::now());
}

std::string hex(const unsigned char* data, size_t size) {
    std::ostringstream out;
    for (size_t i = 0; i < size; ++i)
        out << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(data[i]);
    return out.str();
}

std::string random_hex(size_t bytes) {
    std::vector<unsigned char> data(bytes);
    if (RAND_bytes(data.data(), static_cast<int>(bytes)) != 1)
        throw std::runtime_error("Could not generate secure random bytes");
    return hex(data.data(), data.size());
}

std::string sha256(const std::string& value) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(value.data()), value.size(), digest);
    return hex(digest, SHA256_DIGEST_LENGTH);
}

bool constant_time_equal(const std::string& left, const std::string& right) {
    if (left.size() != right.size())
        return false;
    return CRYPTO_memcmp(left.data(), right.data(), left.size()) == 0;
}

std::string scrypt_hash(const std::string& password, const std::string& salt) {
    unsigned char digest[32];
    if (EVP_PBE_scrypt(
            password.c_str(), password.size(),
            reinterpret_cast<const unsigned char*>(salt.data()), salt.size(),
            16384, 8, 1, 32 * 1024 * 1024,
            digest, sizeof(digest)) != 1) {
        throw std::runtime_error("Could not derive password hash");
    }
    return "scrypt$16384$8$1$" + salt + "$" + hex(digest, sizeof(digest));
}

std::string pbkdf2_hash(const std::string& password, const std::string& salt) {
    unsigned char digest[32];
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                          reinterpret_cast<const unsigned char*>(salt.data()),
                          static_cast<int>(salt.size()), 100000, EVP_sha256(),
                          sizeof(digest), digest) != 1) {
        throw std::runtime_error("Could not derive password hash");
    }
    return "pbkdf2$100000$" + salt + "$" + hex(digest, sizeof(digest));
}

std::string hmac_sha256(const std::string& key, const std::string& value) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_size = 0;
    if (HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
             reinterpret_cast<const unsigned char*>(value.data()), value.size(),
             digest, &digest_size) == nullptr) {
        throw std::runtime_error("Could not hash device identifier");
    }
    return hex(digest, digest_size);
}

bool verify_password(const std::string& password, const std::string& salt, const std::string& stored) {
    if (stored.rfind("pbkdf2$100000$", 0) == 0) {
        const std::string candidate = pbkdf2_hash(password, salt);
        return constant_time_equal(candidate, stored);
    }
    if (stored.rfind("scrypt$", 0) == 0) {
        size_t first = stored.find('$');
        size_t second = stored.find('$', first + 1);
        size_t third = stored.find('$', second + 1);
        size_t fourth = stored.find('$', third + 1);
        size_t hash_marker = stored.find('$', fourth + 1);
        if (hash_marker == std::string::npos)
            return false;
        const std::string embedded_salt = stored.substr(fourth + 1, hash_marker - fourth - 1);
        const std::string candidate = scrypt_hash(password, embedded_salt);
        const std::string encoded = stored.substr(hash_marker + 1);
        return constant_time_equal(candidate.substr(candidate.rfind('$') + 1), encoded);
    }
    return constant_time_equal(sha256(salt + password), stored);
}

std::mutex rate_mutex;
std::unordered_map<std::string, std::deque<std::chrono::steady_clock::time_point>> rate_events;

bool rate_limit(const std::string& key, size_t limit, std::chrono::seconds window) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(rate_mutex);
    auto& events = rate_events[key];
    while (!events.empty() && now - events.front() > window)
        events.pop_front();
    if (events.size() >= limit)
        return false;
    events.push_back(now);
    return true;
}

std::string request_key(const httplib::Request& request, const std::string& route) {
    return route + "|" + (request.remote_addr.empty() ? "unknown" : request.remote_addr);
}

bool valid_text(const std::string& value, size_t max, bool allow_empty = true) {
    if (!allow_empty && value.empty())
        return false;
    if (value.size() > max)
        return false;
    for (unsigned char c : value) {
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t')
            return false;
    }
    return true;
}

bool valid_single_line_text(const std::string& value, size_t max,
                            bool allow_empty = true) {
    if (!valid_text(value, max, allow_empty))
        return false;
    if (value.find('\n') != std::string::npos ||
        value.find('\r') != std::string::npos ||
        value.find('\t') != std::string::npos)
        return false;
    return std::find(value.begin(), value.end(), '\x7f') == value.end();
}

bool valid_display_name(const std::string& value) {
    if (!valid_text(value, 50, false))
        return false;
    if (value.find("\xE2\x80\xAE") != std::string::npos ||
        value.find("\xE2\x80\xAD") != std::string::npos)
        return false;
    for (unsigned char c : value) {
        if (c < 0x20 || c == 0x7f)
            return false;
    }
    return true;
}

bool valid_studio_vector(const json& value, double minimum, double maximum) {
    if (!value.is_array() || value.size() != 3)
        return false;
    for (const json& component : value) {
        if (!component.is_number())
            return false;
        const double number = component.get<double>();
        if (!std::isfinite(number) || number < minimum || number > maximum)
            return false;
    }
    return true;
}

bool valid_studio_text(const std::string& value, size_t max,
                       bool allow_empty = true) {
    return valid_text(value, max, allow_empty) &&
           std::find(value.begin(), value.end(), '\x7f') == value.end();
}

bool valid_studio_project(const json& project) {
    if (!project.is_object() || !project.contains("version") ||
        !project["version"].is_number_integer() || project["version"] != 1 ||
        !project.contains("name") || !project["name"].is_string() ||
        !project.contains("script") || !project["script"].is_string() ||
        !project.contains("parts") || !project["parts"].is_array() ||
        !valid_single_line_text(project["name"].get<std::string>(), 80, false) ||
        !valid_studio_text(project["script"].get<std::string>(), 16384) ||
        (project.contains("description") &&
         (!project["description"].is_string() ||
          !valid_studio_text(project["description"].get<std::string>(), 2000))) ||
        project["parts"].size() > 256)
        return false;

    std::vector<std::string> names;
    for (const json& part : project["parts"]) {
        if (!part.is_object() || !part.contains("name") ||
            !part["name"].is_string() ||
            !valid_single_line_text(part["name"].get<std::string>(), 48, false) ||
            !part.contains("position") || !part.contains("size") ||
            !part.contains("rotation") || !part.contains("color") ||
            !valid_studio_vector(part["position"], -10000.0, 10000.0) ||
            !valid_studio_vector(part["size"], 0.05, 1000.0) ||
            !valid_studio_vector(part["rotation"], -36000.0, 36000.0) ||
            !valid_studio_vector(part["color"], 0.0, 1.0))
            return false;
        const std::string name = part["name"].get<std::string>();
        if (std::find(names.begin(), names.end(), name) != names.end())
            return false;
        names.push_back(name);
    }
    return true;
}

bool valid_http_url(const std::string& value) {
    if (value.empty())
        return true;
    std::string prefix = value.substr(0, std::min<size_t>(value.size(), 8));
    std::transform(prefix.begin(), prefix.end(), prefix.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    return prefix.rfind("https://", 0) == 0 || prefix.rfind("http://", 0) == 0;
}

bool valid_asset_object_key(const std::string& key) {
    if (key.rfind("assets/", 0) != 0)
        return false;
    const size_t separator = key.find('/', 7);
    if (separator == std::string::npos || separator == 7 ||
        key.size() - separator - 1 != 32)
        return false;
    for (size_t i = 7; i < separator; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(key[i])))
            return false;
    }
    for (size_t i = separator + 1; i < key.size(); ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(key[i])))
            return false;
    }
    return true;
}

void exec_sql(const std::string& sql) {
    char* error = nullptr;
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error) != SQLITE_OK) {
        std::string message = error ? error : "unknown SQLite error";
        sqlite3_free(error);
        throw std::runtime_error(message);
    }
}

void initialize_database(const std::string& path) {
    std::filesystem::path db_path(path);
    if (db_path.has_parent_path())
        std::filesystem::create_directories(db_path.parent_path());

    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));

    exec_sql("PRAGMA foreign_keys = ON;");
    exec_sql("PRAGMA journal_mode = WAL;");
    exec_sql("PRAGMA busy_timeout = 5000;");
    exec_sql(R"SQL(
        CREATE TABLE IF NOT EXISTS users (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT NOT NULL UNIQUE COLLATE NOCASE,
            display_name TEXT NOT NULL,
            password_salt TEXT NOT NULL,
            password_hash TEXT NOT NULL,
            bio TEXT NOT NULL DEFAULT '',
            avatar_color TEXT NOT NULL DEFAULT 'blue',
            status TEXT NOT NULL DEFAULT 'offline',
            balance INTEGER NOT NULL DEFAULT 0,
            role TEXT NOT NULL DEFAULT 'user',
            created_at TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS sessions (
            token_hash TEXT PRIMARY KEY,
            user_id INTEGER NOT NULL,
            expires_at TEXT NOT NULL,
            created_at TEXT NOT NULL,
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS games (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            owner_id INTEGER NOT NULL,
            name TEXT NOT NULL,
            description TEXT NOT NULL DEFAULT '',
            genre TEXT NOT NULL DEFAULT 'All',
            is_private INTEGER NOT NULL DEFAULT 0,
            max_players INTEGER NOT NULL DEFAULT 50,
            visits INTEGER NOT NULL DEFAULT 0,
            playing INTEGER NOT NULL DEFAULT 0,
            icon_url TEXT NOT NULL DEFAULT '',
            place_url TEXT NOT NULL DEFAULT '',
            created_at TEXT NOT NULL,
            updated_at TEXT NOT NULL,
            FOREIGN KEY(owner_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS game_projects (
            game_id INTEGER PRIMARY KEY,
            project_json TEXT NOT NULL,
            updated_at TEXT NOT NULL,
            FOREIGN KEY(game_id) REFERENCES games(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS assets (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            creator_id INTEGER NOT NULL,
            name TEXT NOT NULL,
            description TEXT NOT NULL DEFAULT '',
            asset_type TEXT NOT NULL,
            content_url TEXT NOT NULL DEFAULT '',
            price INTEGER NOT NULL DEFAULT 0,
            state TEXT NOT NULL DEFAULT 'pending',
            created_at TEXT NOT NULL,
            FOREIGN KEY(creator_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS inventory (
            user_id INTEGER NOT NULL,
            asset_id INTEGER NOT NULL,
            acquired_at TEXT NOT NULL,
            PRIMARY KEY(user_id, asset_id),
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE,
            FOREIGN KEY(asset_id) REFERENCES assets(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS friendships (
            requester_id INTEGER NOT NULL,
            addressee_id INTEGER NOT NULL,
            status TEXT NOT NULL DEFAULT 'pending',
            created_at TEXT NOT NULL,
            updated_at TEXT NOT NULL,
            PRIMARY KEY(requester_id, addressee_id),
            FOREIGN KEY(requester_id) REFERENCES users(id) ON DELETE CASCADE,
            FOREIGN KEY(addressee_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS groups_table (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            owner_id INTEGER NOT NULL,
            name TEXT NOT NULL UNIQUE,
            description TEXT NOT NULL DEFAULT '',
            member_count INTEGER NOT NULL DEFAULT 1,
            created_at TEXT NOT NULL,
            FOREIGN KEY(owner_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS group_members (
            group_id INTEGER NOT NULL,
            user_id INTEGER NOT NULL,
            role TEXT NOT NULL DEFAULT 'member',
            joined_at TEXT NOT NULL,
            PRIMARY KEY(group_id, user_id),
            FOREIGN KEY(group_id) REFERENCES groups_table(id) ON DELETE CASCADE,
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS messages (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            sender_id INTEGER NOT NULL,
            recipient_id INTEGER,
            channel TEXT NOT NULL DEFAULT 'global',
            body TEXT NOT NULL,
            created_at TEXT NOT NULL,
            FOREIGN KEY(sender_id) REFERENCES users(id) ON DELETE CASCADE,
            FOREIGN KEY(recipient_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS transactions (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id INTEGER NOT NULL,
            amount INTEGER NOT NULL,
            kind TEXT NOT NULL,
            reference TEXT NOT NULL DEFAULT '',
            created_at TEXT NOT NULL,
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS game_servers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            game_id INTEGER NOT NULL,
            address TEXT NOT NULL,
            port INTEGER NOT NULL,
            max_players INTEGER NOT NULL,
            player_count INTEGER NOT NULL DEFAULT 0,
            status TEXT NOT NULL DEFAULT 'running',
            created_at TEXT NOT NULL,
            FOREIGN KEY(game_id) REFERENCES games(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS reports (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            reporter_id INTEGER NOT NULL,
            target_type TEXT NOT NULL,
            target_id INTEGER NOT NULL,
            reason TEXT NOT NULL,
            status TEXT NOT NULL DEFAULT 'open',
            created_at TEXT NOT NULL,
            FOREIGN KEY(reporter_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS anticheat_events (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id INTEGER NOT NULL,
            event_type TEXT NOT NULL,
            details TEXT NOT NULL DEFAULT '',
            game_id INTEGER,
            status TEXT NOT NULL DEFAULT 'open',
            reviewed_by INTEGER,
            reviewed_at TEXT,
            created_at TEXT NOT NULL,
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE,
            FOREIGN KEY(game_id) REFERENCES games(id) ON DELETE SET NULL,
            FOREIGN KEY(reviewed_by) REFERENCES users(id) ON DELETE SET NULL
        );
        CREATE TABLE IF NOT EXISTS anticheat_device_ids (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id INTEGER NOT NULL,
            device_hash TEXT NOT NULL,
            first_seen_at TEXT NOT NULL,
            last_seen_at TEXT NOT NULL,
            UNIQUE(user_id, device_hash),
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS asset_objects (
            object_key TEXT PRIMARY KEY,
            asset_id INTEGER NOT NULL,
            content_type TEXT NOT NULL,
            etag TEXT NOT NULL,
            created_at TEXT NOT NULL,
            FOREIGN KEY(asset_id) REFERENCES assets(id) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_anticheat_events_status_created
            ON anticheat_events(status, created_at DESC);
        CREATE INDEX IF NOT EXISTS idx_anticheat_device_ids_hash
            ON anticheat_device_ids(device_hash, last_seen_at DESC);
        CREATE TABLE IF NOT EXISTS moderation_actions (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            target_user_id INTEGER NOT NULL,
            actor_id INTEGER NOT NULL,
            action TEXT NOT NULL,
            reason TEXT NOT NULL,
            expires_at TEXT,
            revoked_at TEXT,
            created_at TEXT NOT NULL,
            FOREIGN KEY(target_user_id) REFERENCES users(id) ON DELETE CASCADE,
            FOREIGN KEY(actor_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_moderation_actions_active
            ON moderation_actions(target_user_id, action, revoked_at, expires_at);
        CREATE TABLE IF NOT EXISTS game_visits (
            user_id INTEGER NOT NULL,
            game_id INTEGER NOT NULL,
            visited_at TEXT NOT NULL,
            PRIMARY KEY(user_id, game_id),
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE,
            FOREIGN KEY(game_id) REFERENCES games(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS game_players (
            game_id INTEGER NOT NULL,
            user_id INTEGER NOT NULL,
            x REAL NOT NULL DEFAULT 0,
            y REAL NOT NULL DEFAULT 0,
            z REAL NOT NULL DEFAULT 0,
            yaw REAL NOT NULL DEFAULT 0,
            last_seen_at TEXT NOT NULL,
            PRIMARY KEY(game_id, user_id),
            FOREIGN KEY(game_id) REFERENCES games(id) ON DELETE CASCADE,
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_game_players_activity
            ON game_players(game_id, last_seen_at DESC);
        CREATE TABLE IF NOT EXISTS audit_log (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            actor_id INTEGER,
            action TEXT NOT NULL,
            target_type TEXT NOT NULL,
            target_id INTEGER,
            details TEXT NOT NULL DEFAULT '',
            created_at TEXT NOT NULL
        );
    )SQL");
    sqlite3_stmt* columns = nullptr;
    bool has_token = false;
    bool has_token_hash = false;
    if (sqlite3_prepare_v2(db, "PRAGMA table_info(sessions)", -1, &columns, nullptr) == SQLITE_OK) {
        while (sqlite3_step(columns) == SQLITE_ROW) {
            const unsigned char* name = sqlite3_column_text(columns, 1);
            if (name) {
                const std::string column_name(reinterpret_cast<const char*>(name));
                has_token = has_token || column_name == "token";
                has_token_hash = has_token_hash || column_name == "token_hash";
            }
        }
        sqlite3_finalize(columns);
    }
    if (!has_token_hash)
        exec_sql("ALTER TABLE sessions ADD COLUMN token_hash TEXT NOT NULL DEFAULT '';");
    if (has_token) {
        exec_sql("BEGIN IMMEDIATE");
        exec_sql("DROP TABLE IF EXISTS sessions_worker_compatible");
        exec_sql(
            "CREATE TABLE sessions_worker_compatible ("
            "token_hash TEXT PRIMARY KEY, user_id INTEGER NOT NULL, expires_at TEXT NOT NULL, "
            "created_at TEXT NOT NULL, FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE)");
        sqlite3_stmt* old_sessions = nullptr;
        sqlite3_stmt* new_session = nullptr;
        if (sqlite3_prepare_v2(db,
                "SELECT token, token_hash, user_id, expires_at, created_at FROM sessions",
                -1, &old_sessions, nullptr) != SQLITE_OK ||
            sqlite3_prepare_v2(db,
                "INSERT OR REPLACE INTO sessions_worker_compatible"
                "(token_hash, user_id, expires_at, created_at) VALUES(?, ?, ?, ?)",
                -1, &new_session, nullptr) != SQLITE_OK) {
            if (old_sessions) sqlite3_finalize(old_sessions);
            if (new_session) sqlite3_finalize(new_session);
            exec_sql("ROLLBACK");
            throw std::runtime_error(sqlite3_errmsg(db));
        }
        auto read_migration_text = [](sqlite3_stmt* statement, int column) {
            const unsigned char* value = sqlite3_column_text(statement, column);
            return value ? std::string(reinterpret_cast<const char*>(value)) : "";
        };
        auto bind_migration_text = [](sqlite3_stmt* statement, int index,
                                      const std::string& value) {
            sqlite3_bind_text(statement, index, value.c_str(), -1, SQLITE_TRANSIENT);
        };
        bool migration_failed = false;
        int read_status = SQLITE_OK;
        while ((read_status = sqlite3_step(old_sessions)) == SQLITE_ROW) {
            std::string token_hash = read_migration_text(old_sessions, 1);
            if (token_hash.empty())
                token_hash = sha256(read_migration_text(old_sessions, 0));
            sqlite3_reset(new_session);
            sqlite3_clear_bindings(new_session);
            bind_migration_text(new_session, 1, token_hash);
            sqlite3_bind_int64(new_session, 2, sqlite3_column_int64(old_sessions, 2));
            bind_migration_text(new_session, 3, read_migration_text(old_sessions, 3));
            bind_migration_text(new_session, 4, read_migration_text(old_sessions, 4));
            if (sqlite3_step(new_session) != SQLITE_DONE) {
                migration_failed = true;
                break;
            }
        }
        if (read_status != SQLITE_DONE)
            migration_failed = true;
        sqlite3_finalize(old_sessions);
        sqlite3_finalize(new_session);
        if (migration_failed) {
            exec_sql("ROLLBACK");
            throw std::runtime_error("Could not migrate sessions to Worker-compatible schema");
        }
        exec_sql("DROP TABLE sessions");
        exec_sql("ALTER TABLE sessions_worker_compatible RENAME TO sessions");
        exec_sql("COMMIT");
    }
    bool has_avatar_color = false;
    if (sqlite3_prepare_v2(db, "PRAGMA table_info(users)", -1, &columns, nullptr) == SQLITE_OK) {
        while (sqlite3_step(columns) == SQLITE_ROW) {
            const unsigned char* name = sqlite3_column_text(columns, 1);
            if (name && std::string(reinterpret_cast<const char*>(name)) == "avatar_color")
                has_avatar_color = true;
        }
        sqlite3_finalize(columns);
    }
    if (!has_avatar_color)
        exec_sql("ALTER TABLE users ADD COLUMN avatar_color TEXT NOT NULL DEFAULT 'blue';");
    exec_sql("CREATE UNIQUE INDEX IF NOT EXISTS idx_groups_name_nocase ON groups_table(name COLLATE NOCASE);");
    exec_sql("CREATE INDEX IF NOT EXISTS idx_messages_channel ON messages(channel, id);");
    exec_sql("CREATE INDEX IF NOT EXISTS idx_reports_created ON reports(created_at DESC);");
}

sqlite3_stmt* prepare(const std::string& sql) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
    return stmt;
}

void bind_text(sqlite3_stmt* stmt, int index, const std::string& value) {
    sqlite3_bind_text(stmt, index, value.c_str(), -1, SQLITE_TRANSIENT);
}

std::string column_text(sqlite3_stmt* stmt, int index) {
    const unsigned char* value = sqlite3_column_text(stmt, index);
    return value ? reinterpret_cast<const char*>(value) : "";
}

json row_object(sqlite3_stmt* stmt, const std::vector<std::string>& columns) {
    json row;
    for (size_t i = 0; i < columns.size(); ++i) {
        const int column = static_cast<int>(i);
        const int type = sqlite3_column_type(stmt, column);
        if (type == SQLITE_INTEGER)
            row[columns[i]] = sqlite3_column_int64(stmt, column);
        else if (type == SQLITE_FLOAT)
            row[columns[i]] = sqlite3_column_double(stmt, column);
        else if (type == SQLITE_NULL)
            row[columns[i]] = nullptr;
        else
            row[columns[i]] = column_text(stmt, column);
    }
    return row;
}

struct AuthUser {
    long long id = 0;
    std::string username;
    std::string role;
};

std::optional<AuthUser> authenticate(const httplib::Request& request) {
    const auto auth = request.get_header_value("Authorization");
    if (auth.rfind("Bearer ", 0) != 0)
        return std::nullopt;
    const std::string token = auth.substr(7);
    const std::string token_hash = sha256(token);
    sqlite3_stmt* stmt = prepare(
        "SELECT u.id, u.username, u.role FROM sessions s "
        "JOIN users u ON u.id=s.user_id "
        "WHERE s.token_hash=? AND s.expires_at > ?");
    bind_text(stmt, 1, token_hash);
    bind_text(stmt, 2, now_iso());
    std::optional<AuthUser> result;
    if (sqlite3_step(stmt) == SQLITE_ROW)
        result = AuthUser{sqlite3_column_int64(stmt, 0), column_text(stmt, 1), column_text(stmt, 2)};
    sqlite3_finalize(stmt);
    return result;
}

void set_json_response(httplib::Response& response, int status, const json& body) {
    response.status = status;
    response.set_content(body.dump(), "application/json");
}

void success(httplib::Response& response, const json& body = json::object(), int status = 200) {
    set_json_response(response, status, body);
}

void error(httplib::Response& response, int status, const std::string& message) {
    set_json_response(response, status, json{{"error", message}});
}

bool require_auth(const httplib::Request& request, httplib::Response& response, AuthUser& user) {
    auto auth = authenticate(request);
    if (!auth) {
        error(response, 401, "Authentication required");
        return false;
    }
    user = *auth;
    return true;
}

bool require_admin(const httplib::Request& request, httplib::Response& response, AuthUser& user) {
    if (!require_auth(request, response, user))
        return false;
    if (user.role != "admin") {
        error(response, 403, "Admin access required");
        return false;
    }
    return true;
}

bool valid_username(const std::string& username) {
    if (username.size() < 3 || username.size() > 32)
        return false;
    for (unsigned char c : username)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}

json public_user(long long id) {
    sqlite3_stmt* stmt = prepare(
        "SELECT id, username, display_name, bio, created_at, avatar_color "
        "FROM users WHERE id=?");
    sqlite3_bind_int64(stmt, 1, id);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return nullptr;
    }
    json user = row_object(stmt, {"id", "username", "displayName", "bio", "createdAt", "avatarColor"});
    sqlite3_finalize(stmt);
    return user;
}

json private_user(long long id) {
    sqlite3_stmt* stmt = prepare(
        "SELECT id, username, display_name, bio, status, balance, role, created_at, avatar_color "
        "FROM users WHERE id=?");
    sqlite3_bind_int64(stmt, 1, id);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return nullptr;
    }
    json user = row_object(stmt, {"id", "username", "displayName", "bio", "status", "balance", "role", "createdAt", "avatarColor"});
    sqlite3_finalize(stmt);
    return user;
}

void audit_log(long long actor_id, const std::string& action, const std::string& target_type,
               long long target_id, const std::string& details = "") {
    sqlite3_stmt* stmt = prepare(
        "INSERT INTO audit_log(actor_id, action, target_type, target_id, details, created_at) "
        "VALUES(?, ?, ?, ?, ?, ?)");
    sqlite3_bind_int64(stmt, 1, actor_id);
    bind_text(stmt, 2, action);
    bind_text(stmt, 3, target_type);
    sqlite3_bind_int64(stmt, 4, target_id);
    bind_text(stmt, 5, details);
    bind_text(stmt, 6, now_iso());
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
}

json game_object(sqlite3_stmt* stmt) {
    json game = row_object(stmt, {
        "id", "ownerId", "name", "description", "genre", "isPrivate",
        "maxPlayers", "visits", "playing", "iconUrl", "placeUrl", "createdAt", "updatedAt"
    });
    game["isPrivate"] = sqlite3_column_int(stmt, 5) != 0;
    return game;
}

} // namespace

int main(int argc, char** argv) {
    std::string database = "data/klyro.sqlite";
    std::string host = "127.0.0.1";
    std::string asset_directory = "data/assets";
    std::string asset_base_url;
    int port = 8080;
    std::string tls_cert;
    std::string tls_key;
    const char* configured_device_secret = std::getenv("DEVICE_ID_HMAC_SECRET");
    const std::string device_hmac_secret = configured_device_secret
        ? configured_device_secret : "";

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--port" && i + 1 < argc)
            port = std::stoi(argv[++i]);
        else if (arg == "--host" && i + 1 < argc)
            host = argv[++i];
        else if (arg == "--database" && i + 1 < argc)
            database = argv[++i];
        else if (arg == "--asset-directory" && i + 1 < argc)
            asset_directory = argv[++i];
        else if (arg == "--asset-base-url" && i + 1 < argc)
            asset_base_url = argv[++i];
        else if (arg == "--tls-cert" && i + 1 < argc)
            tls_cert = argv[++i];
        else if (arg == "--tls-key" && i + 1 < argc)
            tls_key = argv[++i];
        else if (arg == "--help") {
            std::cout << "Usage: klyro-backend [--host 127.0.0.1] [--port 8080] "
                         "[--database data/klyro.sqlite] [--asset-directory data/assets] "
                         "[--asset-base-url http://127.0.0.1:8080/assets] "
                         "[--tls-cert cert.pem --tls-key key.pem]\n";
            return 0;
        }
    }
    if (asset_base_url.empty()) {
        asset_base_url = std::string(tls_cert.empty() ? "http://" : "https://") +
            "127.0.0.1:" + std::to_string(port) + "/assets";
    }

    try {
        initialize_database(database);
    } catch (const std::exception& exception) {
        std::cerr << "Database initialization failed: " << exception.what() << '\n';
        return 1;
    }

    std::unique_ptr<httplib::Server> server;
    if (!tls_cert.empty() || !tls_key.empty()) {
        if (tls_cert.empty() || tls_key.empty()) {
            std::cerr << "Both --tls-cert and --tls-key are required\n";
            return 1;
        }
        server = std::make_unique<httplib::SSLServer>(tls_cert.c_str(), tls_key.c_str());
    } else {
        server = std::make_unique<httplib::Server>();
    }
    server->set_payload_max_length(100 * 1024 * 1024);
    server->set_pre_routing_handler([](const httplib::Request& request, httplib::Response& response) {
        response.set_header("X-Content-Type-Options", "nosniff");
        response.set_header("X-Frame-Options", "DENY");
        response.set_header("Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'");
        response.set_header("Referrer-Policy", "no-referrer");
        response.set_header("Access-Control-Allow-Origin", "*");
        response.set_header("Access-Control-Allow-Headers", "Authorization, Content-Type");
        response.set_header("Access-Control-Allow-Methods", "GET,POST,PATCH,PUT,DELETE,OPTIONS");
        if (request.method == "OPTIONS") {
            response.status = 204;
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });
    server->set_error_handler([](const httplib::Request&, httplib::Response& response) {
        if (response.status == 404)
            set_json_response(response, 404, json{{"error", "Not found"}});
        else if (response.status == 413)
            set_json_response(response, 413, json{{"error", "Payload too large"}});
    });
    server->set_keep_alive_max_count(100);

    server->Get("/assets/", [](const httplib::Request&, httplib::Response& response) {
        error(response, 404, "Asset key is required");
    });

    server->Get(R"(/assets/(.+))", [asset_directory](const httplib::Request& request,
                                                      httplib::Response& response) {
        const std::string object_key = request.matches[1];
        if (!valid_asset_object_key(object_key)) {
            error(response, 404, "Asset not found");
            return;
        }
        std::string content_type;
        std::string etag;
        {
            std::lock_guard<std::mutex> lock(database_mutex);
            sqlite3_stmt* stmt = prepare(
                "SELECT content_type, etag FROM asset_objects WHERE object_key=?");
            bind_text(stmt, 1, object_key);
            if (sqlite3_step(stmt) != SQLITE_ROW) {
                sqlite3_finalize(stmt);
                error(response, 404, "Asset not found");
                return;
            }
            content_type = column_text(stmt, 0);
            etag = column_text(stmt, 1);
            sqlite3_finalize(stmt);
        }
        std::ifstream input(std::filesystem::path(asset_directory) / object_key,
                            std::ios::binary);
        if (!input) {
            error(response, 404, "Asset not found");
            return;
        }
        std::ostringstream content;
        content << input.rdbuf();
        response.set_content(content.str(), content_type);
        response.set_header("ETag", "\"" + etag + "\"");
    });

    server->Get("/health", [](const httplib::Request&, httplib::Response& response) {
        success(response, {{"status", "ok"}, {"service", "klyro-backend"}, {"time", now_iso()}});
    });

    server->Get("/", [](const httplib::Request&, httplib::Response& response) {
        success(response, {
            {"name", "Klyro Backend"},
            {"version", "1.0.0"},
            {"docs", "/api/v1"}
        });
    });

    server->Get("/api/v1", [](const httplib::Request&, httplib::Response& response) {
        success(response, {
            {"auth", {"/api/v1/auth/signup", "/api/v1/auth/login", "/api/v1/auth/logout"}},
            {"users", "/api/v1/users"},
            {"games", "/api/v1/games"},
            {"gameRooms", {
                {"join", "/api/v1/games/:id/join"},
                {"sync", "/api/v1/games/:id/sync"},
                {"leave", "/api/v1/games/:id/leave"}
            }},
            {"assets", "/api/v1/assets"},
            {"assetUpload", "/api/v1/assets/:id/upload"},
            {"friends", "/api/v1/friends"},
            {"groups", "/api/v1/groups"},
            {"messages", "/api/v1/messages"},
            {"economy", "/api/v1/economy"},
            {"moderation", "/api/v1/reports"},
            {"antiCheat", "/api/v1/anticheat/events"},
            {"antiCheatDevice", "/api/v1/anticheat/device-id"},
            {"antiCheatDevices", "/api/v1/admin/anticheat/devices"},
            {"sanctions", "/api/v1/moderation/me"}
        });
    });

    server->Post("/api/v1/auth/signup", [](const httplib::Request& request, httplib::Response& response) {
        if (!rate_limit(request_key(request, "signup"), 5, std::chrono::hours(1))) {
            error(response, 429, "Too many signup attempts");
            return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }

        if (!body.contains("username") || !body.contains("password"))
            { error(response, 400, "username and password are required"); return; }
        const std::string username = body["username"].get<std::string>();
        const std::string password = body["password"].get<std::string>();
        if (!valid_username(username)) { error(response, 400, "Invalid username"); return; }
        if (password.size() < 8 || password.size() > 128) { error(response, 400, "Password must be 8-128 characters"); return; }
        const std::string display_name = body.value("displayName", username);
        if (!valid_display_name(display_name)) { error(response, 400, "Invalid display name"); return; }

        std::lock_guard<std::mutex> lock(database_mutex);
        const std::string salt = random_hex(16);
        const std::string hash = pbkdf2_hash(password, salt);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO users(username, display_name, password_salt, password_hash, bio, created_at) "
            "VALUES(?, ?, ?, ?, '', ?)");
        bind_text(stmt, 1, username);
        bind_text(stmt, 2, display_name);
        bind_text(stmt, 3, salt);
        bind_text(stmt, 4, hash);
        bind_text(stmt, 5, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            const bool duplicate =
                std::string(sqlite3_errmsg(db)).find("UNIQUE") != std::string::npos;
            sqlite3_finalize(stmt);
            error(response, duplicate ? 409 : 500,
                  duplicate ? "Username already exists" : "Could not create user");
            return;
        }
        sqlite3_finalize(stmt);
        sqlite3_stmt* id_stmt = prepare("SELECT id FROM users WHERE username=?");
        bind_text(id_stmt, 1, username);
        sqlite3_step(id_stmt);
        long long id = sqlite3_column_int64(id_stmt, 0);
        sqlite3_finalize(id_stmt);
        success(response, public_user(id), 201);
    });

    server->Post("/api/v1/auth/login", [](const httplib::Request& request, httplib::Response& response) {
        if (!rate_limit(request_key(request, "login"), 10, std::chrono::minutes(1))) {
            error(response, 429, "Too many login attempts");
            return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("username") || !body.contains("password"))
            { error(response, 400, "username and password are required"); return; }
        const std::string username = body["username"].get<std::string>();
        const std::string password = body["password"].get<std::string>();

        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, password_salt, password_hash, role FROM users WHERE username=?");
        bind_text(stmt, 1, username);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            pbkdf2_hash(password, random_hex(16));
            error(response, 401, "Invalid credentials");
            return;
        }
        long long id = sqlite3_column_int64(stmt, 0);
        std::string salt = column_text(stmt, 1);
        std::string expected = column_text(stmt, 2);
        std::string role = column_text(stmt, 3);
        sqlite3_finalize(stmt);
        if (!verify_password(password, salt, expected)) {
            error(response, 401, "Invalid credentials");
            return;
        }
        sqlite3_stmt* ban = prepare(
            "SELECT reason, expires_at FROM moderation_actions "
            "WHERE target_user_id=? AND action='ban' AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?) ORDER BY id DESC LIMIT 1");
        sqlite3_bind_int64(ban, 1, id);
        bind_text(ban, 2, now_iso());
        if (sqlite3_step(ban) == SQLITE_ROW) {
            const std::string reason = column_text(ban, 0);
            const std::string expires_at = column_text(ban, 1);
            sqlite3_finalize(ban);
            success(response, {
                {"error", "Account is banned"},
                {"reason", reason},
                {"expiresAt", expires_at.empty() ? json(nullptr) : json(expires_at)}
            }, 403);
            return;
        }
        sqlite3_finalize(ban);
        if (expected.rfind("pbkdf2$100000$", 0) != 0) {
            const std::string rehashed = pbkdf2_hash(password, salt);
            sqlite3_stmt* rehash = prepare("UPDATE users SET password_hash=? WHERE id=?");
            bind_text(rehash, 1, rehashed);
            sqlite3_bind_int64(rehash, 2, id);
            sqlite3_step(rehash);
            sqlite3_finalize(rehash);
        }

        const std::string token = random_hex(32);
        const std::string token_hash = sha256(token);
        const std::string now = now_iso();
        // Sessions are valid for 30 days.
        const std::string expires_at = iso_time(
            std::chrono::system_clock::now() + std::chrono::hours(24 * 30));
        exec_sql("DELETE FROM sessions WHERE expires_at <= '" + now + "'");
        stmt = prepare("INSERT INTO sessions(token_hash, user_id, expires_at, created_at) VALUES(?, ?, ?, ?)");
        bind_text(stmt, 1, token_hash);
        sqlite3_bind_int64(stmt, 2, id);
        bind_text(stmt, 3, expires_at);
        bind_text(stmt, 4, now);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not create session");
            return;
        }
        sqlite3_finalize(stmt);
        exec_sql("UPDATE users SET status='online' WHERE id=" + std::to_string(id));
        audit_log(id, "login", "user", id);
        json result = private_user(id);
        result["token"] = token;
        result["role"] = role;
        success(response, result);
    });

    server->Post("/api/v1/auth/logout", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser user;
        if (!require_auth(request, response, user))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        const auto auth = request.get_header_value("Authorization");
        sqlite3_stmt* stmt = prepare("DELETE FROM sessions WHERE token_hash=?");
        bind_text(stmt, 1, sha256(auth.substr(7)));
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        exec_sql("UPDATE users SET status='offline' WHERE id=" + std::to_string(user.id));
        success(response, {{"message", "Logged out"}});
    });

    server->Post("/api/v1/auth/logout-all", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser user;
        if (!require_auth(request, response, user))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare("DELETE FROM sessions WHERE user_id=?");
        sqlite3_bind_int64(stmt, 1, user.id);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        exec_sql("UPDATE users SET status='offline' WHERE id=" + std::to_string(user.id));
        success(response, {{"message", "Logged out everywhere"}});
    });

    server->Post("/api/v1/auth/change-password", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser user;
        if (!require_auth(request, response, user))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("currentPassword") || !body.contains("newPassword")) {
            error(response, 400, "currentPassword and newPassword are required"); return;
        }
        const std::string current = body["currentPassword"].get<std::string>();
        const std::string new_password = body["newPassword"].get<std::string>();
        if (new_password.size() < 8 || new_password.size() > 128) {
            error(response, 400, "Password must be 8-128 characters"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare("SELECT password_salt, password_hash FROM users WHERE id=?");
        sqlite3_bind_int64(stmt, 1, user.id);
        if (sqlite3_step(stmt) != SQLITE_ROW) { sqlite3_finalize(stmt); error(response, 404, "User not found"); return; }
        const std::string salt = column_text(stmt, 0);
        const std::string stored = column_text(stmt, 1);
        sqlite3_finalize(stmt);
        if (!verify_password(current, salt, stored)) { error(response, 401, "Invalid credentials"); return; }
        const std::string new_salt = random_hex(16);
        const std::string new_hash = pbkdf2_hash(new_password, new_salt);
        stmt = prepare("UPDATE users SET password_salt=?, password_hash=? WHERE id=?");
        bind_text(stmt, 1, new_salt);
        bind_text(stmt, 2, new_hash);
        sqlite3_bind_int64(stmt, 3, user.id);
        if (sqlite3_step(stmt) != SQLITE_DONE) { sqlite3_finalize(stmt); error(response, 500, "Could not change password"); return; }
        sqlite3_finalize(stmt);
        stmt = prepare("DELETE FROM sessions WHERE user_id=?");
        sqlite3_bind_int64(stmt, 1, user.id);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        success(response, {{"message", "Password changed; please log in again"}});
    });

    server->Get("/api/v1/users/me", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser user;
        if (!require_auth(request, response, user))
            return;
        json result = private_user(user.id);
        if (result.is_null()) { error(response, 404, "User not found"); return; }
        success(response, result);
    });

    server->Get("/api/v1/users", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const std::string search = request.has_param("search") ? request.get_param_value("search") : "";
        int limit = std::min(100, std::max(1, std::stoi(request.has_param("limit") ? request.get_param_value("limit") : "20")));
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, username, display_name, bio, created_at "
            "FROM users WHERE username LIKE ? COLLATE NOCASE OR display_name LIKE ? COLLATE NOCASE "
            "LIMIT ?");
        std::string pattern = "%" + search + "%";
        bind_text(stmt, 1, pattern);
        bind_text(stmt, 2, pattern);
        sqlite3_bind_int(stmt, 3, limit);
        json users = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            users.push_back(row_object(stmt, {"id", "username", "displayName", "bio", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"users", users}});
    });

    server->Get(R"(/api/v1/users/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        json user = public_user(id);
        if (user.is_null()) { error(response, 404, "User not found"); return; }
        success(response, user);
    });

    server->Patch(R"(/api/v1/users/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        if (auth.id != id && auth.role != "admin") { error(response, 403, "Cannot modify this user"); return; }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        std::string avatar_color;
        if (body.contains("avatarColor")) {
            if (!body["avatarColor"].is_string()) {
                error(response, 400, "Invalid avatar color"); return;
            }
            avatar_color = body["avatarColor"].get<std::string>();
            if (avatar_color != "blue" && avatar_color != "purple" &&
                avatar_color != "green" && avatar_color != "red") {
                error(response, 400, "Invalid avatar color"); return;
            }
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        if (body.contains("displayName")) {
            if (!body["displayName"].is_string()) { error(response, 400, "Invalid display name"); return; }
            const std::string display_name = body["displayName"].get<std::string>();
            if (!valid_display_name(display_name)) { error(response, 400, "Invalid display name"); return; }
            sqlite3_stmt* stmt = prepare("UPDATE users SET display_name=? WHERE id=?");
            bind_text(stmt, 1, display_name);
            sqlite3_bind_int64(stmt, 2, id);
            if (sqlite3_step(stmt) != SQLITE_DONE) { sqlite3_finalize(stmt); error(response, 500, "Could not update user"); return; }
            sqlite3_finalize(stmt);
        }
        if (body.contains("bio")) {
            if (!body["bio"].is_string() || !valid_text(body["bio"].get<std::string>(), 500)) {
                error(response, 400, "Bio must be at most 500 characters"); return;
            }
            sqlite3_stmt* stmt = prepare("UPDATE users SET bio=? WHERE id=?");
            bind_text(stmt, 1, body["bio"].get<std::string>());
            sqlite3_bind_int64(stmt, 2, id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
        if (body.contains("avatarColor")) {
            sqlite3_stmt* stmt = prepare("UPDATE users SET avatar_color=? WHERE id=?");
            bind_text(stmt, 1, avatar_color);
            sqlite3_bind_int64(stmt, 2, id);
            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                error(response, 500, "Could not update avatar");
                return;
            }
            sqlite3_finalize(stmt);
        }
        success(response, public_user(id));
    });

    server->Get("/api/v1/games", [](const httplib::Request& request, httplib::Response& response) {
        const std::string search = request.has_param("search") ? request.get_param_value("search") : "";
        int limit = std::min(100, std::max(1, std::stoi(request.has_param("limit") ? request.get_param_value("limit") : "20")));
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, owner_id, name, description, genre, is_private, max_players, visits, "
            "(SELECT COUNT(*) FROM game_players gp WHERE gp.game_id=games.id "
            "AND gp.last_seen_at >= strftime('%Y-%m-%dT%H:%M:%fZ','now','-15 seconds')) AS playing, "
            "icon_url, place_url, created_at, updated_at FROM games "
            "WHERE is_private=0 AND name LIKE ? COLLATE NOCASE ORDER BY playing DESC, visits DESC LIMIT ?");
        std::string pattern = "%" + search + "%";
        bind_text(stmt, 1, pattern);
        sqlite3_bind_int(stmt, 2, limit);
        json games = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            games.push_back(game_object(stmt));
        sqlite3_finalize(stmt);
        success(response, {{"games", games}});
    });

    server->Post("/api/v1/games", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("name") || body["name"].get<std::string>().empty()) {
            error(response, 400, "name is required"); return;
        }
        const std::string name = body["name"].get<std::string>();
        const std::string description = body.value("description", "");
        const std::string icon_url = body.value("iconUrl", "");
        const std::string place_url = body.value("placeUrl", "");
        if (!valid_text(name, 100, false) || !valid_text(description, 2000) ||
            !valid_http_url(icon_url) || !valid_http_url(place_url) ||
            body.value("maxPlayers", 50) < 1 || body.value("maxPlayers", 50) > 200) {
            error(response, 400, "Invalid game fields"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        const std::string now = now_iso();
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO games(owner_id, name, description, genre, is_private, max_players, icon_url, place_url, created_at, updated_at) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, name);
        bind_text(stmt, 3, description);
        bind_text(stmt, 4, body.value("genre", "All"));
        sqlite3_bind_int(stmt, 5, body.value("isPrivate", false) ? 1 : 0);
        sqlite3_bind_int(stmt, 6, body.value("maxPlayers", 50));
        bind_text(stmt, 7, icon_url);
        bind_text(stmt, 8, place_url);
        bind_text(stmt, 9, now);
        bind_text(stmt, 10, now);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not create game");
            return;
        }
        long long id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        sqlite3_stmt* get = prepare(
            "SELECT id, owner_id, name, description, genre, is_private, max_players, visits, playing, "
            "icon_url, place_url, created_at, updated_at FROM games WHERE id=?");
        sqlite3_bind_int64(get, 1, id);
        sqlite3_step(get);
        json game = game_object(get);
        sqlite3_finalize(get);
        success(response, game, 201);
    });

    server->Get(R"(/api/v1/games/(\d+)/project)",
        [](const httplib::Request& request, httplib::Response& response) {
            AuthUser auth;
            if (!require_auth(request, response, auth))
                return;
            const long long id = std::stoll(request.matches[1]);
            std::lock_guard<std::mutex> lock(database_mutex);
            sqlite3_stmt* game = prepare(
                "SELECT owner_id, is_private FROM games WHERE id=?");
            sqlite3_bind_int64(game, 1, id);
            if (sqlite3_step(game) != SQLITE_ROW) {
                sqlite3_finalize(game);
                error(response, 404, "Game not found");
                return;
            }
            const long long owner_id = sqlite3_column_int64(game, 0);
            const bool is_private = sqlite3_column_int(game, 1) != 0;
            sqlite3_finalize(game);
            if (is_private && auth.id != owner_id && auth.role != "admin") {
                error(response, 404, "Game not found");
                return;
            }

            sqlite3_stmt* project = prepare(
                "SELECT project_json, updated_at FROM game_projects WHERE game_id=?");
            sqlite3_bind_int64(project, 1, id);
            if (sqlite3_step(project) != SQLITE_ROW) {
                sqlite3_finalize(project);
                error(response, 404, "Game project not found");
                return;
            }
            const auto* project_text = reinterpret_cast<const char*>(
                sqlite3_column_text(project, 0));
            const std::string serialized = project_text ? project_text : "";
            const auto* updated_text = reinterpret_cast<const char*>(
                sqlite3_column_text(project, 1));
            const std::string updated_at = updated_text ? updated_text : "";
            sqlite3_finalize(project);
            const json project_json = json::parse(serialized, nullptr, false);
            if (project_json.is_discarded()) {
                error(response, 500, "Stored game project is invalid");
                return;
            }
            success(response, {{"project", project_json}, {"updatedAt", updated_at}});
        });

    server->Put(R"(/api/v1/games/(\d+)/project)",
        [](const httplib::Request& request, httplib::Response& response) {
            AuthUser auth;
            if (!require_auth(request, response, auth))
                return;
            if (request.body.size() > 262144) {
                error(response, 413, "Studio project exceeds the 256 KB limit");
                return;
            }
            const long long id = std::stoll(request.matches[1]);
            json body;
            try { body = json::parse(request.body); }
            catch (...) { error(response, 400, "Invalid JSON"); return; }
            if (!body.is_object() || !body.contains("project") ||
                !valid_studio_project(body["project"])) {
                error(response, 400, "Invalid Studio project");
                return;
            }

            std::lock_guard<std::mutex> lock(database_mutex);
            sqlite3_stmt* game = prepare(
                "SELECT owner_id FROM games WHERE id=?");
            sqlite3_bind_int64(game, 1, id);
            if (sqlite3_step(game) != SQLITE_ROW) {
                sqlite3_finalize(game);
                error(response, 404, "Game not found");
                return;
            }
            const long long owner_id = sqlite3_column_int64(game, 0);
            sqlite3_finalize(game);
            if (auth.id != owner_id && auth.role != "admin") {
                error(response, 403, "Cannot edit this game");
                return;
            }

            sqlite3_stmt* save = prepare(
                "INSERT INTO game_projects(game_id, project_json, updated_at) VALUES(?, ?, ?) "
                "ON CONFLICT(game_id) DO UPDATE SET project_json=excluded.project_json, "
                "updated_at=excluded.updated_at");
            sqlite3_bind_int64(save, 1, id);
            bind_text(save, 2, body["project"].dump());
            const std::string updated_at = now_iso();
            bind_text(save, 3, updated_at);
            if (sqlite3_step(save) != SQLITE_DONE) {
                sqlite3_finalize(save);
                error(response, 500, "Could not save Studio project");
                return;
            }
            sqlite3_finalize(save);
            success(response, {{"message", "Project saved"}, {"updatedAt", updated_at}});
        });

    server->Get(R"(/api/v1/games/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, owner_id, name, description, genre, is_private, max_players, visits, playing, "
            "icon_url, place_url, created_at, updated_at FROM games WHERE id=?");
        sqlite3_bind_int64(stmt, 1, id);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            error(response, 404, "Game not found");
            return;
        }
        const bool is_private = sqlite3_column_int(stmt, 5) != 0;
        const long long owner_id = sqlite3_column_int64(stmt, 1);
        if (is_private && auth.id != owner_id && auth.role != "admin") {
            sqlite3_finalize(stmt);
            error(response, 404, "Game not found");
            return;
        }
        json game = game_object(stmt);
        sqlite3_finalize(stmt);
        success(response, game);
    });

    server->Patch(R"(/api/v1/games/(\d+))",
        [](const httplib::Request& request, httplib::Response& response) {
            AuthUser auth;
            if (!require_auth(request, response, auth))
                return;
            json body;
            try { body = json::parse(request.body); }
            catch (...) { error(response, 400, "Invalid JSON"); return; }
            if (!body.is_object() || !body.contains("name") ||
                !body["name"].is_string() ||
                !valid_text(body["name"].get<std::string>(), 100, false) ||
                (body.contains("description") &&
                 (!body["description"].is_string() ||
                  !valid_text(body["description"].get<std::string>(), 2000)))) {
                error(response, 400, "Invalid game fields");
                return;
            }

            const long long id = std::stoll(request.matches[1]);
            std::lock_guard<std::mutex> lock(database_mutex);
            sqlite3_stmt* owner = prepare(
                "SELECT owner_id FROM games WHERE id=?");
            sqlite3_bind_int64(owner, 1, id);
            if (sqlite3_step(owner) != SQLITE_ROW) {
                sqlite3_finalize(owner);
                error(response, 404, "Game not found");
                return;
            }
            const long long owner_id = sqlite3_column_int64(owner, 0);
            sqlite3_finalize(owner);
            if (auth.id != owner_id && auth.role != "admin") {
                error(response, 403, "Cannot edit this game");
                return;
            }

            sqlite3_stmt* update = prepare(
                "UPDATE games SET name=?, description=?, updated_at=? WHERE id=?");
            bind_text(update, 1, body["name"].get<std::string>());
            bind_text(update, 2, body.value("description", ""));
            const std::string updated_at = now_iso();
            bind_text(update, 3, updated_at);
            sqlite3_bind_int64(update, 4, id);
            if (sqlite3_step(update) != SQLITE_DONE) {
                sqlite3_finalize(update);
                error(response, 500, "Could not update game");
                return;
            }
            sqlite3_finalize(update);
            success(response, {{"message", "Game updated"},
                               {"updatedAt", updated_at}});
        });

    server->Post(R"(/api/v1/games/(\d+)/visit)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const std::string visit_rate_key = "game_visit|" + std::to_string(auth.id);
        if (!rate_limit(visit_rate_key, 60, std::chrono::minutes(1))) {
            error(response, 429, "Too many visit requests"); return;
        }
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* restriction = prepare(
            "SELECT 1 FROM moderation_actions WHERE target_user_id=? "
            "AND action='game_restriction' AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?) LIMIT 1");
        sqlite3_bind_int64(restriction, 1, auth.id);
        bind_text(restriction, 2, now_iso());
        if (sqlite3_step(restriction) == SQLITE_ROW) {
            sqlite3_finalize(restriction);
            error(response, 403, "Game access is restricted");
            return;
        }
        sqlite3_finalize(restriction);
        sqlite3_stmt* stmt = prepare("SELECT owner_id, is_private FROM games WHERE id=?");
        sqlite3_bind_int64(stmt, 1, id);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            error(response, 404, "Game not found");
            return;
        }
        const long long owner_id = sqlite3_column_int64(stmt, 0);
        const bool is_private = sqlite3_column_int(stmt, 1) != 0;
        sqlite3_finalize(stmt);
        if (is_private && auth.id != owner_id) {
            error(response, 404, "Game not found");
            return;
        }
        exec_sql("BEGIN IMMEDIATE");
        stmt = prepare(
            "INSERT INTO game_visits(user_id, game_id, visited_at) VALUES(?, ?, ?) "
            "ON CONFLICT(user_id, game_id) DO UPDATE SET visited_at=excluded.visited_at");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, id);
        bind_text(stmt, 3, now_iso());
        const bool visit_saved = sqlite3_step(stmt) == SQLITE_DONE;
        sqlite3_finalize(stmt);
        if (!visit_saved) {
            exec_sql("ROLLBACK");
            error(response, 500, "Could not record game visit");
            return;
        }
        stmt = prepare("UPDATE games SET visits=visits+1 WHERE id=?");
        sqlite3_bind_int64(stmt, 1, id);
        const bool game_updated = sqlite3_step(stmt) == SQLITE_DONE;
        sqlite3_finalize(stmt);
        if (!game_updated) {
            exec_sql("ROLLBACK");
            error(response, 500, "Could not record game visit");
            return;
        }
        exec_sql("COMMIT");

        stmt = prepare("SELECT id, address, port, max_players, player_count FROM game_servers "
                       "WHERE game_id=? AND status='running' AND player_count < max_players ORDER BY player_count DESC LIMIT 1");
        sqlite3_bind_int64(stmt, 1, id);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            json server_info = row_object(stmt, {"id", "address", "port", "maxPlayers", "playerCount"});
            sqlite3_finalize(stmt);
            success(response, {{"gameId", id}, {"server", server_info}});
        } else {
            sqlite3_finalize(stmt);
            success(response, {{"gameId", id}, {"server", nullptr}, {"message", "No available server"}});
        }
    });

    server->Post(R"(/api/v1/games/(\d+)/join)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        if (!rate_limit("game_join|" + std::to_string(auth.id), 30, std::chrono::minutes(1))) {
            error(response, 429, "Too many game joins"); return;
        }
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* restriction = prepare(
            "SELECT 1 FROM moderation_actions WHERE target_user_id=? "
            "AND action='game_restriction' AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?) LIMIT 1");
        sqlite3_bind_int64(restriction, 1, auth.id);
        bind_text(restriction, 2, now_iso());
        if (sqlite3_step(restriction) == SQLITE_ROW) {
            sqlite3_finalize(restriction);
            error(response, 403, "Game access is restricted");
            return;
        }
        sqlite3_finalize(restriction);

        sqlite3_stmt* game = prepare("SELECT owner_id, is_private, max_players FROM games WHERE id=?");
        sqlite3_bind_int64(game, 1, id);
        if (sqlite3_step(game) != SQLITE_ROW) {
            sqlite3_finalize(game);
            error(response, 404, "Game not found");
            return;
        }
        const long long owner_id = sqlite3_column_int64(game, 0);
        const bool is_private = sqlite3_column_int(game, 1) != 0;
        const int max_players = sqlite3_column_int(game, 2);
        sqlite3_finalize(game);
        if (is_private && auth.id != owner_id) {
            error(response, 404, "Game not found");
            return;
        }

        const std::string now = now_iso();
        const std::string active_since = iso_time(
            std::chrono::system_clock::now() - std::chrono::seconds(15));
        sqlite3_stmt* stale = prepare("DELETE FROM game_players WHERE game_id=? AND last_seen_at<?");
        sqlite3_bind_int64(stale, 1, id);
        bind_text(stale, 2, active_since);
        const int stale_status = sqlite3_step(stale);
        sqlite3_finalize(stale);
        if (stale_status != SQLITE_DONE) {
            error(response, 500, "Could not clear stale game players");
            return;
        }

        sqlite3_stmt* existing = prepare("SELECT 1 FROM game_players WHERE game_id=? AND user_id=?");
        sqlite3_bind_int64(existing, 1, id);
        sqlite3_bind_int64(existing, 2, auth.id);
        const int existing_status = sqlite3_step(existing);
        const bool already_joined = existing_status == SQLITE_ROW;
        sqlite3_finalize(existing);
        if (existing_status != SQLITE_ROW && existing_status != SQLITE_DONE) {
            error(response, 500, "Could not check game room membership");
            return;
        }
        sqlite3_stmt* count_stmt = prepare("SELECT COUNT(*) FROM game_players WHERE game_id=?");
        sqlite3_bind_int64(count_stmt, 1, id);
        const int count_status = sqlite3_step(count_stmt);
        if (count_status != SQLITE_ROW) {
            sqlite3_finalize(count_stmt);
            error(response, 500, "Could not count game room players");
            return;
        }
        const int player_count = sqlite3_column_int(count_stmt, 0);
        sqlite3_finalize(count_stmt);
        if (!already_joined && player_count >= max_players) {
            error(response, 409, "Game server is full");
            return;
        }

        exec_sql("BEGIN IMMEDIATE");
        sqlite3_stmt* join = prepare(
            "INSERT INTO game_players(game_id, user_id, x, y, z, yaw, last_seen_at) "
            "VALUES(?, ?, 0, 0, 9, 0, ?) ON CONFLICT(game_id, user_id) DO UPDATE SET "
            "x=0, y=0, z=9, yaw=0, last_seen_at=excluded.last_seen_at");
        sqlite3_bind_int64(join, 1, id);
        sqlite3_bind_int64(join, 2, auth.id);
        bind_text(join, 3, now);
        const bool joined = sqlite3_step(join) == SQLITE_DONE;
        sqlite3_finalize(join);
        if (!joined) {
            exec_sql("ROLLBACK");
            error(response, 500, "Could not join game server");
            return;
        }
        sqlite3_stmt* visit = prepare(
            "INSERT INTO game_visits(user_id, game_id, visited_at) VALUES(?, ?, ?) "
            "ON CONFLICT(user_id, game_id) DO UPDATE SET visited_at=excluded.visited_at");
        sqlite3_bind_int64(visit, 1, auth.id);
        sqlite3_bind_int64(visit, 2, id);
        bind_text(visit, 3, now);
        const bool visit_saved = sqlite3_step(visit) == SQLITE_DONE;
        sqlite3_finalize(visit);
        if (!visit_saved) {
            exec_sql("ROLLBACK");
            error(response, 500, "Could not record game visit");
            return;
        }
        sqlite3_stmt* increment = prepare("UPDATE games SET visits=visits+1 WHERE id=?");
        sqlite3_bind_int64(increment, 1, id);
        const bool visit_counted = sqlite3_step(increment) == SQLITE_DONE;
        sqlite3_finalize(increment);
        if (!visit_counted) {
            exec_sql("ROLLBACK");
            error(response, 500, "Could not record game visit");
            return;
        }
        exec_sql("COMMIT");

        json players = json::array();
        sqlite3_stmt* player_rows = prepare(
            "SELECT gp.user_id, u.display_name, u.avatar_color, gp.x, gp.y, gp.z, gp.yaw "
            "FROM game_players gp JOIN users u ON u.id=gp.user_id "
            "WHERE gp.game_id=? AND gp.last_seen_at>=? ORDER BY gp.user_id");
        sqlite3_bind_int64(player_rows, 1, id);
        bind_text(player_rows, 2, active_since);
        int player_status = SQLITE_OK;
        while ((player_status = sqlite3_step(player_rows)) == SQLITE_ROW) {
            players.push_back(row_object(player_rows,
                {"userId", "displayName", "avatarColor", "x", "y", "z", "yaw"}));
        }
        sqlite3_finalize(player_rows);
        if (player_status != SQLITE_DONE) {
            error(response, 500, "Could not read game room players");
            return;
        }
        success(response, {
            {"gameId", id},
            {"server", {{"id", id}, {"maxPlayers", max_players},
                        {"playerCount", players.size()}}},
            {"players", players}
        });
    });

    server->Post(R"(/api/v1/games/(\d+)/sync)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        if (!rate_limit("game_sync|" + std::to_string(auth.id), 180, std::chrono::minutes(1))) {
            error(response, 429, "Too many game updates"); return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.is_object() || !body.contains("x") || !body["x"].is_number() ||
            !body.contains("y") || !body["y"].is_number() ||
            !body.contains("z") || !body["z"].is_number() ||
            !body.contains("yaw") || !body["yaw"].is_number()) {
            error(response, 400, "Player position is required"); return;
        }
        const double x = body["x"].get<double>();
        const double y = body["y"].get<double>();
        const double z = body["z"].get<double>();
        const double yaw = body["yaw"].get<double>();
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
            !std::isfinite(yaw) || std::abs(x) > 10000.0 || std::abs(z) > 10000.0 ||
            y < -100.0 || y > 1000.0 || std::abs(yaw) > 7.0) {
            error(response, 400, "Player position is out of range"); return;
        }
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* restriction = prepare(
            "SELECT 1 FROM moderation_actions WHERE target_user_id=? "
            "AND action='game_restriction' AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?) LIMIT 1");
        sqlite3_bind_int64(restriction, 1, auth.id);
        bind_text(restriction, 2, now_iso());
        if (sqlite3_step(restriction) == SQLITE_ROW) {
            sqlite3_finalize(restriction);
            sqlite3_stmt* remove_player = prepare(
                "DELETE FROM game_players WHERE game_id=? AND user_id=?");
            sqlite3_bind_int64(remove_player, 1, id);
            sqlite3_bind_int64(remove_player, 2, auth.id);
            sqlite3_step(remove_player);
            sqlite3_finalize(remove_player);
            error(response, 403, "Game access is restricted");
            return;
        }
        sqlite3_finalize(restriction);
        sqlite3_stmt* update = prepare(
            "UPDATE game_players SET x=?, y=?, z=?, yaw=?, last_seen_at=? "
            "WHERE game_id=? AND user_id=?");
        sqlite3_bind_double(update, 1, x);
        sqlite3_bind_double(update, 2, y);
        sqlite3_bind_double(update, 3, z);
        sqlite3_bind_double(update, 4, yaw);
        bind_text(update, 5, now_iso());
        sqlite3_bind_int64(update, 6, id);
        sqlite3_bind_int64(update, 7, auth.id);
        const bool updated = sqlite3_step(update) == SQLITE_DONE && sqlite3_changes(db) > 0;
        sqlite3_finalize(update);
        if (!updated) {
            error(response, 409, "Join the game server before syncing");
            return;
        }

        const std::string active_since = iso_time(
            std::chrono::system_clock::now() - std::chrono::seconds(15));
        json players = json::array();
        sqlite3_stmt* player_rows = prepare(
            "SELECT gp.user_id, u.display_name, u.avatar_color, gp.x, gp.y, gp.z, gp.yaw "
            "FROM game_players gp JOIN users u ON u.id=gp.user_id "
            "WHERE gp.game_id=? AND gp.last_seen_at>=? ORDER BY gp.user_id");
        sqlite3_bind_int64(player_rows, 1, id);
        bind_text(player_rows, 2, active_since);
        int player_status = SQLITE_OK;
        while ((player_status = sqlite3_step(player_rows)) == SQLITE_ROW) {
            players.push_back(row_object(player_rows,
                {"userId", "displayName", "avatarColor", "x", "y", "z", "yaw"}));
        }
        sqlite3_finalize(player_rows);
        if (player_status != SQLITE_DONE) {
            error(response, 500, "Could not read game room players");
            return;
        }
        success(response, {{"gameId", id}, {"players", players}});
    });

    server->Post(R"(/api/v1/games/(\d+)/leave)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* leave = prepare("DELETE FROM game_players WHERE game_id=? AND user_id=?");
        sqlite3_bind_int64(leave, 1, id);
        sqlite3_bind_int64(leave, 2, auth.id);
        if (sqlite3_step(leave) != SQLITE_DONE) {
            sqlite3_finalize(leave);
            error(response, 500, "Could not leave game server");
            return;
        }
        sqlite3_finalize(leave);
        success(response, {{"gameId", id}});
    });

    server->Delete(R"(/api/v1/games/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* owner = prepare("SELECT owner_id, is_private FROM games WHERE id=?");
        sqlite3_bind_int64(owner, 1, id);
        if (sqlite3_step(owner) != SQLITE_ROW) {
            sqlite3_finalize(owner);
            error(response, 404, "Game not found");
            return;
        }
        long long owner_id = sqlite3_column_int64(owner, 0);
        const bool is_private = sqlite3_column_int(owner, 1) != 0;
        sqlite3_finalize(owner);
        if (is_private && auth.id != owner_id && auth.role != "admin") {
            error(response, 404, "Game not found");
            return;
        }
        if (auth.id != owner_id && auth.role != "admin") { error(response, 403, "Cannot delete this game"); return; }
        sqlite3_stmt* stmt = prepare("DELETE FROM games WHERE id=?");
        sqlite3_bind_int64(stmt, 1, id);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        success(response, {{"message", "Game deleted"}});
    });

    server->Post("/api/v1/assets", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("name") || !body.contains("assetType")) {
            error(response, 400, "name and assetType are required"); return;
        }
        const std::string name = body["name"].get<std::string>();
        const std::string description = body.value("description", "");
        const std::string asset_type = body["assetType"].get<std::string>();
        const std::string content_url = body.value("contentUrl", "");
        long long price = body.value("price", 0);
        if (!valid_text(name, 100, false) || !valid_text(description, 2000) ||
            !valid_text(asset_type, 50, false) || !valid_http_url(content_url) || price < 0 || price > 100000000) {
            error(response, 400, "Invalid asset fields"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO assets(creator_id, name, description, asset_type, content_url, price, state, created_at) "
            "VALUES(?, ?, ?, ?, ?, ?, 'pending', ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, name);
        bind_text(stmt, 3, description);
        bind_text(stmt, 4, asset_type);
        bind_text(stmt, 5, content_url);
        sqlite3_bind_int64(stmt, 6, price);
        bind_text(stmt, 7, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not create asset");
            return;
        }
        long long id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        success(response, {{"id", id}, {"state", "pending"}}, 201);
    });

    server->Get("/api/v1/assets", [](const httplib::Request& request, httplib::Response& response) {
        const std::string type = request.has_param("type") ? request.get_param_value("type") : "";
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, creator_id, name, description, asset_type, content_url, price, state, created_at "
            "FROM assets WHERE state='approved' AND (?='' OR asset_type=?) ORDER BY id DESC");
        bind_text(stmt, 1, type);
        bind_text(stmt, 2, type);
        json assets = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            assets.push_back(row_object(stmt, {"id", "creatorId", "name", "description", "assetType", "contentUrl", "price", "state", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"assets", assets}});
    });

    server->Post(R"(/api/v1/assets/(\d+)/upload)",
                 [asset_directory, asset_base_url](const httplib::Request& request,
                                                    httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const std::string upload_rate_key = "asset_upload|" + std::to_string(auth.id);
        if (!rate_limit(upload_rate_key, 20, std::chrono::hours(1))) {
            error(response, 429, "Too many asset uploads");
            return;
        }
        const long long asset_id = std::stoll(request.matches[1]);
        {
            std::lock_guard<std::mutex> lock(database_mutex);
            sqlite3_stmt* stmt = prepare("SELECT creator_id FROM assets WHERE id=?");
            sqlite3_bind_int64(stmt, 1, asset_id);
            if (sqlite3_step(stmt) != SQLITE_ROW) {
                sqlite3_finalize(stmt);
                error(response, 404, "Asset not found");
                return;
            }
            const long long creator_id = sqlite3_column_int64(stmt, 0);
            sqlite3_finalize(stmt);
            if (creator_id != auth.id && auth.role != "admin") {
                error(response, 403, "Cannot modify this asset");
                return;
            }
        }

        std::string content_type = request.get_header_value("Content-Type");
        if (content_type.empty())
            content_type = "application/octet-stream";
        bool valid_content_type = valid_text(content_type, 128, false);
        for (unsigned char character : content_type) {
            if (character < 0x20 || character == 0x7f)
                valid_content_type = false;
        }
        if (!valid_content_type) {
            error(response, 400, "Invalid content type");
            return;
        }

        const std::string object_key =
            "assets/" + std::to_string(asset_id) + "/" + random_hex(16);
        const std::filesystem::path file_path =
            std::filesystem::path(asset_directory) / object_key;
        std::error_code file_error;
        std::filesystem::create_directories(file_path.parent_path(), file_error);
        if (file_error) {
            error(response, 500, "Could not store asset");
            return;
        }
        {
            std::ofstream output(file_path, std::ios::binary | std::ios::trunc);
            if (!output ||
                !output.write(request.body.data(),
                              static_cast<std::streamsize>(request.body.size()))) {
                output.close();
                std::filesystem::remove(file_path, file_error);
                error(response, 500, "Could not store asset");
                return;
            }
        }

        std::string base_url = asset_base_url;
        while (!base_url.empty() && base_url.back() == '/')
            base_url.pop_back();
        const std::string content_url = base_url + "/" + object_key;
        const std::string etag = sha256(request.body);
        bool saved = false;
        {
            std::lock_guard<std::mutex> lock(database_mutex);
            exec_sql("BEGIN IMMEDIATE");
            sqlite3_stmt* owner = prepare("SELECT creator_id FROM assets WHERE id=?");
            sqlite3_bind_int64(owner, 1, asset_id);
            const bool exists = sqlite3_step(owner) == SQLITE_ROW;
            const long long creator_id = exists ? sqlite3_column_int64(owner, 0) : 0;
            sqlite3_finalize(owner);
            if (!exists || (creator_id != auth.id && auth.role != "admin")) {
                exec_sql("ROLLBACK");
                std::filesystem::remove(file_path, file_error);
                error(response, exists ? 403 : 404,
                      exists ? "Cannot modify this asset" : "Asset not found");
                return;
            }

            sqlite3_stmt* object = prepare(
                "INSERT INTO asset_objects(object_key, asset_id, content_type, etag, created_at) "
                "VALUES(?, ?, ?, ?, ?)");
            bind_text(object, 1, object_key);
            sqlite3_bind_int64(object, 2, asset_id);
            bind_text(object, 3, content_type);
            bind_text(object, 4, etag);
            bind_text(object, 5, now_iso());
            const bool object_saved = sqlite3_step(object) == SQLITE_DONE;
            sqlite3_finalize(object);
            if (!object_saved) {
                exec_sql("ROLLBACK");
                std::filesystem::remove(file_path, file_error);
                error(response, 500, "Could not store asset");
                return;
            }
            sqlite3_stmt* update = prepare("UPDATE assets SET content_url=? WHERE id=?");
            bind_text(update, 1, content_url);
            sqlite3_bind_int64(update, 2, asset_id);
            saved = sqlite3_step(update) == SQLITE_DONE;
            sqlite3_finalize(update);
            if (saved)
                exec_sql("COMMIT");
            else
                exec_sql("ROLLBACK");
        }
        if (!saved) {
            std::filesystem::remove(file_path, file_error);
            error(response, 500, "Could not store asset");
            return;
        }
        success(response, {{"id", asset_id}, {"contentUrl", content_url}});
    });

    server->Post(R"(/api/v1/assets/(\d+)/purchase)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long asset_id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        exec_sql("BEGIN IMMEDIATE");
        sqlite3_stmt* asset = prepare("SELECT price, state FROM assets WHERE id=?");
        sqlite3_bind_int64(asset, 1, asset_id);
        if (sqlite3_step(asset) != SQLITE_ROW) {
            sqlite3_finalize(asset);
            exec_sql("ROLLBACK");
            error(response, 404, "Asset not found");
            return;
        }
        long long price = sqlite3_column_int64(asset, 0);
        std::string state = column_text(asset, 1);
        sqlite3_finalize(asset);
        if (price < 0) { exec_sql("ROLLBACK"); error(response, 500, "Invalid asset price"); return; }
        if (state != "approved") { exec_sql("ROLLBACK"); error(response, 400, "Asset is not for sale"); return; }

        sqlite3_stmt* balance_stmt = prepare("SELECT balance FROM users WHERE id=?");
        sqlite3_bind_int64(balance_stmt, 1, auth.id);
        sqlite3_step(balance_stmt);
        long long balance = sqlite3_column_int64(balance_stmt, 0);
        sqlite3_finalize(balance_stmt);
        if (price > balance) { exec_sql("ROLLBACK"); error(response, 402, "Insufficient balance"); return; }

        sqlite3_stmt* owned = prepare("SELECT 1 FROM inventory WHERE user_id=? AND asset_id=?");
        sqlite3_bind_int64(owned, 1, auth.id);
        sqlite3_bind_int64(owned, 2, asset_id);
        if (sqlite3_step(owned) == SQLITE_ROW) {
            sqlite3_finalize(owned);
            exec_sql("ROLLBACK");
            error(response, 409, "Asset already owned");
            return;
        }
        sqlite3_finalize(owned);

        sqlite3_stmt* stmt = prepare("UPDATE users SET balance=balance-? WHERE id=?");
        sqlite3_bind_int64(stmt, 1, price);
        sqlite3_bind_int64(stmt, 2, auth.id);
        if (sqlite3_step(stmt) != SQLITE_DONE) { sqlite3_finalize(stmt); exec_sql("ROLLBACK"); error(response, 500, "Could not complete purchase"); return; }
        sqlite3_finalize(stmt);
        stmt = prepare("INSERT INTO inventory(user_id, asset_id, acquired_at) VALUES(?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, asset_id);
        bind_text(stmt, 3, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) { sqlite3_finalize(stmt); exec_sql("ROLLBACK"); error(response, 500, "Could not complete purchase"); return; }
        sqlite3_finalize(stmt);
        stmt = prepare("INSERT INTO transactions(user_id, amount, kind, reference, created_at) VALUES(?, ?, 'purchase', ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, -price);
        bind_text(stmt, 3, std::to_string(asset_id));
        bind_text(stmt, 4, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) { sqlite3_finalize(stmt); exec_sql("ROLLBACK"); error(response, 500, "Could not complete purchase"); return; }
        sqlite3_finalize(stmt);
        exec_sql("COMMIT");
        success(response, {{"message", "Asset purchased"}});
    });

    server->Get("/api/v1/inventory", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT a.id, a.name, a.asset_type, a.content_url, a.price, i.acquired_at "
            "FROM inventory i JOIN assets a ON a.id=i.asset_id WHERE i.user_id=?");
        sqlite3_bind_int64(stmt, 1, auth.id);
        json assets = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            assets.push_back(row_object(stmt, {"id", "name", "assetType", "contentUrl", "price", "acquiredAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"assets", assets}});
    });

    server->Post(R"(/api/v1/friends/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long addressee = std::stoll(request.matches[1]);
        if (addressee == auth.id) { error(response, 400, "Cannot friend yourself"); return; }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* check = prepare("SELECT id FROM users WHERE id=?");
        sqlite3_bind_int64(check, 1, addressee);
        if (sqlite3_step(check) != SQLITE_ROW) {
            sqlite3_finalize(check);
            error(response, 404, "User not found");
            return;
        }
        sqlite3_finalize(check);
        sqlite3_stmt* existing = prepare(
            "SELECT status FROM friendships WHERE "
            "(requester_id=? AND addressee_id=?) OR (requester_id=? AND addressee_id=?) LIMIT 1");
        sqlite3_bind_int64(existing, 1, auth.id);
        sqlite3_bind_int64(existing, 2, addressee);
        sqlite3_bind_int64(existing, 3, addressee);
        sqlite3_bind_int64(existing, 4, auth.id);
        if (sqlite3_step(existing) == SQLITE_ROW) {
            const std::string status = column_text(existing, 0);
            sqlite3_finalize(existing);
            success(response, {{"status", status}});
            return;
        }
        sqlite3_finalize(existing);
        const std::string now = now_iso();
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO friendships(requester_id, addressee_id, status, created_at, updated_at) "
            "VALUES(?, ?, 'pending', ?, ?) "
            "ON CONFLICT(requester_id, addressee_id) DO NOTHING");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, addressee);
        bind_text(stmt, 3, now);
        bind_text(stmt, 4, now);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        success(response, {{"status", "pending"}}, 201);
    });

    server->Post(R"(/api/v1/friends/(\d+)/accept)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long requester = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "UPDATE friendships SET status='accepted', updated_at=? WHERE "
            "(requester_id=? AND addressee_id=?) OR (requester_id=? AND addressee_id=?)");
        bind_text(stmt, 1, now_iso());
        sqlite3_bind_int64(stmt, 2, requester);
        sqlite3_bind_int64(stmt, 3, auth.id);
        sqlite3_bind_int64(stmt, 4, auth.id);
        sqlite3_bind_int64(stmt, 5, requester);
        sqlite3_step(stmt);
        bool found = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (!found) { error(response, 404, "Friend request not found"); return; }
        success(response, {{"status", "accepted"}});
    });

    server->Get("/api/v1/friends", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT u.id, u.username, u.display_name, u.status "
            "FROM friendships f JOIN users u ON u.id = CASE "
            "WHEN f.requester_id=? THEN f.addressee_id ELSE f.requester_id END "
            "WHERE (f.requester_id=? OR f.addressee_id=?) AND f.status='accepted'");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, auth.id);
        sqlite3_bind_int64(stmt, 3, auth.id);
        json friends = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            friends.push_back(row_object(stmt, {"id", "username", "displayName", "status"}));
        sqlite3_finalize(stmt);
        success(response, {{"friends", friends}});
    });

    server->Get("/api/v1/friends/requests", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT u.id, u.username, u.display_name, f.created_at "
            "FROM friendships f JOIN users u ON u.id=f.requester_id "
            "WHERE f.addressee_id=? AND f.status='pending' ORDER BY f.created_at");
        sqlite3_bind_int64(stmt, 1, auth.id);
        json requests = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            requests.push_back(row_object(stmt, {"id", "username", "displayName", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"requests", requests}});
    });

    server->Post("/api/v1/groups", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("name")) { error(response, 400, "name is required"); return; }
        const std::string name = body["name"].get<std::string>();
        const std::string description = body.value("description", "");
        if (!valid_text(name, 100, false) || !valid_text(description, 2000)) {
            error(response, 400, "Invalid group fields"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        const std::string now = now_iso();
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO groups_table(owner_id, name, description, member_count, created_at) VALUES(?, ?, ?, 1, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, name);
        bind_text(stmt, 3, description);
        bind_text(stmt, 4, now);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 409, "Group name already exists");
            return;
        }
        long long id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        stmt = prepare("INSERT INTO group_members(group_id, user_id, role, joined_at) VALUES(?, ?, 'owner', ?)");
        sqlite3_bind_int64(stmt, 1, id);
        sqlite3_bind_int64(stmt, 2, auth.id);
        bind_text(stmt, 3, now);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        success(response, {{"id", id}, {"name", body["name"]}}, 201);
    });

    server->Get("/api/v1/groups", [](const httplib::Request&, httplib::Response& response) {
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, owner_id, name, description, member_count, created_at "
            "FROM groups_table ORDER BY member_count DESC LIMIT 100");
        json groups = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            groups.push_back(row_object(stmt, {"id", "ownerId", "name", "description", "memberCount", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"groups", groups}});
    });

    server->Post(R"(/api/v1/groups/(\d+)/join)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long group_id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* exists = prepare("SELECT 1 FROM groups_table WHERE id=?");
        sqlite3_bind_int64(exists, 1, group_id);
        if (sqlite3_step(exists) != SQLITE_ROW) {
            sqlite3_finalize(exists);
            error(response, 404, "Group not found");
            return;
        }
        sqlite3_finalize(exists);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO group_members(group_id, user_id, role, joined_at) VALUES(?, ?, 'member', ?) "
            "ON CONFLICT(group_id, user_id) DO NOTHING");
        sqlite3_bind_int64(stmt, 1, group_id);
        sqlite3_bind_int64(stmt, 2, auth.id);
        bind_text(stmt, 3, now_iso());
        sqlite3_step(stmt);
        bool inserted = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (inserted)
            exec_sql("UPDATE groups_table SET member_count=member_count+1 WHERE id=" + std::to_string(group_id));
        success(response, {{"message", inserted ? "Joined group" : "Already a member"}});
    });

    server->Post("/api/v1/messages", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        if (!rate_limit(request_key(request, "message"), 30, std::chrono::minutes(1))) {
            error(response, 429, "Too many messages"); return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("body") || body["body"].get<std::string>().empty()) {
            error(response, 400, "body is required"); return;
        }
        const std::string message_body = body["body"].get<std::string>();
        if (!valid_text(message_body, 4000, false)) {
            error(response, 400, "Message must be 1-4000 characters"); return;
        }
        const std::string channel = body.value("channel", "global");
        if (channel.size() > 100 || (!channel.empty() && channel != "global" && channel != "direct" && channel.rfind("group:", 0) != 0)) {
            error(response, 400, "Invalid channel"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* restriction = prepare(
            "SELECT 1 FROM moderation_actions WHERE target_user_id=? "
            "AND action='chat_restriction' AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?) LIMIT 1");
        sqlite3_bind_int64(restriction, 1, auth.id);
        bind_text(restriction, 2, now_iso());
        if (sqlite3_step(restriction) == SQLITE_ROW) {
            sqlite3_finalize(restriction);
            error(response, 403, "Chat access is restricted"); return;
        }
        sqlite3_finalize(restriction);
        if (body.contains("recipientId") && !body["recipientId"].is_null()) {
            const long long recipient = body["recipientId"].get<long long>();
            sqlite3_stmt* recipient_check = prepare("SELECT 1 FROM users WHERE id=?");
            sqlite3_bind_int64(recipient_check, 1, recipient);
            if (sqlite3_step(recipient_check) != SQLITE_ROW) {
                sqlite3_finalize(recipient_check);
                error(response, 404, "Recipient not found"); return;
            }
            sqlite3_finalize(recipient_check);
            if (recipient == auth.id || channel != "direct") {
                error(response, 400, "Direct messages require recipientId and channel=direct"); return;
            }
        } else if (channel == "direct") {
            error(response, 400, "recipientId is required"); return;
        }
        if (channel.rfind("group:", 0) == 0) {
            const long long group_id = std::strtoll(channel.substr(6).c_str(), nullptr, 10);
            sqlite3_stmt* member = prepare("SELECT 1 FROM group_members WHERE group_id=? AND user_id=?");
            sqlite3_bind_int64(member, 1, group_id);
            sqlite3_bind_int64(member, 2, auth.id);
            if (sqlite3_step(member) != SQLITE_ROW) {
                sqlite3_finalize(member);
                error(response, 403, "Not a group member"); return;
            }
            sqlite3_finalize(member);
        }
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO messages(sender_id, recipient_id, channel, body, created_at) VALUES(?, ?, ?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        if (body.contains("recipientId") && !body["recipientId"].is_null())
            sqlite3_bind_int64(stmt, 2, body["recipientId"].get<long long>());
        else
            sqlite3_bind_null(stmt, 2);
        bind_text(stmt, 3, channel);
        bind_text(stmt, 4, message_body);
        bind_text(stmt, 5, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not send message");
            return;
        }
        long long id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        success(response, {{"id", id}, {"createdAt", now_iso()}}, 201);
    });

    server->Get("/api/v1/messages", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const std::string channel = request.has_param("channel") ? request.get_param_value("channel") : "global";
        std::lock_guard<std::mutex> lock(database_mutex);
        if (channel != "global" && channel != "direct" && channel.rfind("group:", 0) != 0) {
            error(response, 400, "Invalid channel"); return;
        }
        if (channel.rfind("group:", 0) == 0) {
            const long long group_id = std::strtoll(channel.substr(6).c_str(), nullptr, 10);
            sqlite3_stmt* member = prepare("SELECT 1 FROM group_members WHERE group_id=? AND user_id=?");
            sqlite3_bind_int64(member, 1, group_id);
            sqlite3_bind_int64(member, 2, auth.id);
            if (sqlite3_step(member) != SQLITE_ROW) {
                sqlite3_finalize(member);
                error(response, 403, "Not a group member"); return;
            }
            sqlite3_finalize(member);
        }
        sqlite3_stmt* stmt = prepare(
            "SELECT m.id, m.sender_id, u.username, m.recipient_id, m.channel, m.body, m.created_at "
            "FROM messages m JOIN users u ON u.id=m.sender_id "
            "WHERE m.channel=? AND (m.recipient_id IS NULL OR m.recipient_id=? OR m.sender_id=?) "
            "ORDER BY m.id DESC LIMIT 100");
        bind_text(stmt, 1, channel);
        sqlite3_bind_int64(stmt, 2, auth.id);
        sqlite3_bind_int64(stmt, 3, auth.id);
        json messages = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            messages.push_back(row_object(stmt, {"id", "senderId", "senderName", "recipientId", "channel", "body", "createdAt"}));
        sqlite3_finalize(stmt);
        std::reverse(messages.begin(), messages.end());
        success(response, {{"messages", messages}});
    });

    server->Get("/api/v1/economy", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare("SELECT balance FROM users WHERE id=?");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_step(stmt);
        long long balance = sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
        stmt = prepare(
            "SELECT id, amount, kind, reference, created_at FROM transactions "
            "WHERE user_id=? ORDER BY id DESC LIMIT 100");
        sqlite3_bind_int64(stmt, 1, auth.id);
        json transactions = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            transactions.push_back(row_object(stmt, {"id", "amount", "kind", "reference", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"balance", balance}, {"transactions", transactions}});
    });

    server->Post("/api/v1/reports", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        if (!rate_limit(request_key(request, "report"), 5, std::chrono::hours(1))) {
            error(response, 429, "Too many reports"); return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("targetType") || !body.contains("targetId") || !body.contains("reason")) {
            error(response, 400, "targetType, targetId, and reason are required"); return;
        }
        const std::string target_type = body["targetType"].get<std::string>();
        const std::string reason = body["reason"].get<std::string>();
        const long long target_id = body["targetId"].get<long long>();
        if ((target_type != "user" && target_type != "game" && target_type != "asset" && target_type != "message") ||
            target_id <= 0 || !valid_text(reason, 1000, false)) {
            error(response, 400, "Invalid report"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* duplicate = prepare(
            "SELECT 1 FROM reports WHERE reporter_id=? AND target_type=? AND target_id=?");
        sqlite3_bind_int64(duplicate, 1, auth.id);
        bind_text(duplicate, 2, target_type);
        sqlite3_bind_int64(duplicate, 3, target_id);
        if (sqlite3_step(duplicate) == SQLITE_ROW) {
            sqlite3_finalize(duplicate);
            error(response, 409, "Report already submitted"); return;
        }
        sqlite3_finalize(duplicate);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO reports(reporter_id, target_type, target_id, reason, status, created_at) "
            "VALUES(?, ?, ?, ?, 'open', ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, target_type);
        sqlite3_bind_int64(stmt, 3, target_id);
        bind_text(stmt, 4, reason);
        bind_text(stmt, 5, now_iso());
        sqlite3_step(stmt);
        long long id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        success(response, {{"id", id}, {"status", "open"}}, 201);
    });

    server->Get("/api/v1/admin/reports", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, reporter_id, target_type, target_id, reason, status, created_at "
            "FROM reports ORDER BY id DESC");
        json reports = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            reports.push_back(row_object(stmt, {"id", "reporterId", "targetType", "targetId", "reason", "status", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"reports", reports}});
    });

    server->Post("/api/v1/admin/reports/resolve", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("id")) { error(response, 400, "id is required"); return; }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare("UPDATE reports SET status='resolved' WHERE id=?");
        sqlite3_bind_int64(stmt, 1, body["id"].get<long long>());
        sqlite3_step(stmt);
        bool found = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (!found) { error(response, 404, "Report not found"); return; }
        audit_log(auth.id, "resolve_report", "report", body["id"].get<long long>());
        success(response, {{"status", "resolved"}});
    });

    server->Get("/api/v1/moderation/me", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, action, reason, expires_at, created_at FROM moderation_actions "
            "WHERE target_user_id=? AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?) ORDER BY id DESC");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, now_iso());
        json actions = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            actions.push_back(row_object(stmt, {"id", "action", "reason", "expiresAt", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"actions", actions}});
    });

    server->Post("/api/v1/anticheat/events", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const std::string event_rate_key = "anticheat_event|" + std::to_string(auth.id);
        if (!rate_limit(event_rate_key, 20, std::chrono::minutes(1))) {
            error(response, 429, "Too many anti-cheat events"); return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("eventType") || !body["eventType"].is_string() ||
            (body.contains("details") && !body["details"].is_string())) {
            error(response, 400, "Invalid anti-cheat event"); return;
        }
        const std::string event_type = body["eventType"].get<std::string>();
        const std::vector<std::string> event_types = {
            "debugger_detected", "process_integrity_failed", "client_tampering",
            "suspicious_movement", "other"
        };
        const std::string details = body.value("details", "");
        if (std::find(event_types.begin(), event_types.end(), event_type) == event_types.end() ||
            !valid_text(details, 1000)) {
            error(response, 400, "Invalid anti-cheat event"); return;
        }
        long long game_id = 0;
        if (body.contains("gameId") && !body["gameId"].is_null()) {
            if (!body["gameId"].is_number_integer() || body["gameId"].get<long long>() <= 0) {
                error(response, 400, "Invalid gameId"); return;
            }
            game_id = body["gameId"].get<long long>();
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        if (game_id > 0) {
            sqlite3_stmt* game = prepare("SELECT 1 FROM games WHERE id=?");
            sqlite3_bind_int64(game, 1, game_id);
            const bool found = sqlite3_step(game) == SQLITE_ROW;
            sqlite3_finalize(game);
            if (!found) { error(response, 404, "Game not found"); return; }
        }
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO anticheat_events(user_id, event_type, details, game_id, created_at) "
            "VALUES(?, ?, ?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, event_type);
        bind_text(stmt, 3, details);
        if (game_id > 0) sqlite3_bind_int64(stmt, 4, game_id);
        else sqlite3_bind_null(stmt, 4);
        bind_text(stmt, 5, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not record anti-cheat event"); return;
        }
        const long long event_id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        success(response, {{"id", event_id}, {"status", "open"}}, 201);
    });

    server->Post("/api/v1/anticheat/device-id",
                 [device_hmac_secret](const httplib::Request& request,
                                      httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        if (device_hmac_secret.size() < 32 || device_hmac_secret.size() > 4096) {
            error(response, 503, "Device identifier reporting is not configured");
            return;
        }
        const std::string rate_key = "device_report|" + std::to_string(auth.id);
        if (!rate_limit(rate_key, 24, std::chrono::hours(24))) {
            error(response, 429, "Too many device identifier reports");
            return;
        }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.is_object() || !body.contains("hardwareId") ||
            !body["hardwareId"].is_string()) {
            error(response, 400, "Invalid device identifier");
            return;
        }
        const std::string hardware_id = body["hardwareId"].get<std::string>();
        if (!valid_text(hardware_id, 256, false) || hardware_id.size() < 3) {
            error(response, 400, "Invalid device identifier");
            return;
        }
        const std::string device_hash = hmac_sha256(device_hmac_secret, hardware_id);
        const std::string now = now_iso();
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO anticheat_device_ids(user_id, device_hash, first_seen_at, last_seen_at) "
            "VALUES(?, ?, ?, ?) ON CONFLICT(user_id, device_hash) "
            "DO UPDATE SET last_seen_at=excluded.last_seen_at");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, device_hash);
        bind_text(stmt, 3, now);
        bind_text(stmt, 4, now);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not record device identifier");
            return;
        }
        sqlite3_finalize(stmt);
        success(response, {{"status", "recorded"}}, 201);
    });

    server->Get("/api/v1/admin/anticheat/devices",
                [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT d.id, d.user_id, u.username, d.device_hash, d.first_seen_at, d.last_seen_at "
            "FROM anticheat_device_ids d JOIN users u ON u.id=d.user_id "
            "ORDER BY d.last_seen_at DESC LIMIT 100");
        json devices = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            devices.push_back(row_object(stmt, {
                "id", "userId", "username", "deviceHash", "firstSeenAt", "lastSeenAt"
            }));
        sqlite3_finalize(stmt);
        success(response, {{"devices", devices}});
    });

    server->Get("/api/v1/admin/anticheat/events", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT e.id, e.user_id, u.username, e.event_type, e.details, e.game_id, "
            "e.status, e.reviewed_by, e.reviewed_at, e.created_at "
            "FROM anticheat_events e JOIN users u ON u.id=e.user_id "
            "ORDER BY CASE e.status WHEN 'open' THEN 0 ELSE 1 END, e.id DESC LIMIT 100");
        json events = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            events.push_back(row_object(stmt, {
                "id", "userId", "username", "eventType", "details", "gameId",
                "status", "reviewedBy", "reviewedAt", "createdAt"
            }));
        sqlite3_finalize(stmt);
        success(response, {{"events", events}});
    });

    server->Post(R"(/api/v1/admin/anticheat/events/(\d+)/review)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("status") || !body["status"].is_string() ||
            (body["status"] != "confirmed" && body["status"] != "dismissed")) {
            error(response, 400, "status must be confirmed or dismissed"); return;
        }
        const long long event_id = std::stoll(request.matches[1]);
        const std::string status = body["status"].get<std::string>();
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "UPDATE anticheat_events SET status=?, reviewed_by=?, reviewed_at=? "
            "WHERE id=? AND status='open'");
        bind_text(stmt, 1, status);
        sqlite3_bind_int64(stmt, 2, auth.id);
        bind_text(stmt, 3, now_iso());
        sqlite3_bind_int64(stmt, 4, event_id);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not review anti-cheat event"); return;
        }
        const bool changed = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (!changed) { error(response, 404, "Open anti-cheat event not found"); return; }
        audit_log(auth.id, "anticheat_event_" + status, "anticheat_event", event_id);
        success(response, {{"status", status}});
    });

    server->Get("/api/v1/admin/moderation/actions", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT a.id, a.target_user_id, target.username, a.actor_id, actor.username, "
            "a.action, a.reason, a.expires_at, a.revoked_at, a.created_at "
            "FROM moderation_actions a JOIN users target ON target.id=a.target_user_id "
            "JOIN users actor ON actor.id=a.actor_id ORDER BY a.id DESC LIMIT 100");
        json actions = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            actions.push_back(row_object(stmt, {
                "id", "targetUserId", "targetUsername", "actorId", "actorUsername",
                "action", "reason", "expiresAt", "revokedAt", "createdAt"
            }));
        sqlite3_finalize(stmt);
        success(response, {{"actions", actions}});
    });

    server->Post("/api/v1/admin/moderation/actions", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("targetUserId") || !body["targetUserId"].is_number_integer() ||
            !body.contains("action") || !body["action"].is_string() ||
            !body.contains("reason") || !body["reason"].is_string()) {
            error(response, 400, "Invalid moderation action"); return;
        }
        const long long target_id = body["targetUserId"].get<long long>();
        const std::string action = body["action"].get<std::string>();
        const std::string reason = body["reason"].get<std::string>();
        const std::vector<std::string> allowed_actions = {
            "warning", "chat_restriction", "game_restriction", "ban"
        };
        if (target_id <= 0 ||
            std::find(allowed_actions.begin(), allowed_actions.end(), action) == allowed_actions.end() ||
            !valid_text(reason, 500, false) || target_id == auth.id) {
            error(response, 400, "Invalid moderation action"); return;
        }
        std::optional<long long> duration_hours;
        if (body.contains("durationHours") && !body["durationHours"].is_null()) {
            if (!body["durationHours"].is_number_integer()) {
                error(response, 400, "durationHours must be an integer"); return;
            }
            duration_hours = body["durationHours"].get<long long>();
            if (*duration_hours < 1 || *duration_hours > 8760) {
                error(response, 400, "durationHours must be between 1 and 8760"); return;
            }
        }
        std::string expires_at;
        if (duration_hours) {
            expires_at = iso_time(std::chrono::system_clock::now() +
                                  std::chrono::hours(*duration_hours));
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* target = prepare("SELECT 1 FROM users WHERE id=?");
        sqlite3_bind_int64(target, 1, target_id);
        const bool target_exists = sqlite3_step(target) == SQLITE_ROW;
        sqlite3_finalize(target);
        if (!target_exists) { error(response, 404, "User not found"); return; }

        exec_sql("BEGIN IMMEDIATE");
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO moderation_actions(target_user_id, actor_id, action, reason, expires_at, created_at) "
            "VALUES(?, ?, ?, ?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, target_id);
        sqlite3_bind_int64(stmt, 2, auth.id);
        bind_text(stmt, 3, action);
        bind_text(stmt, 4, reason);
        if (expires_at.empty()) sqlite3_bind_null(stmt, 5);
        else bind_text(stmt, 5, expires_at);
        const std::string created_at = now_iso();
        bind_text(stmt, 6, created_at);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            exec_sql("ROLLBACK");
            error(response, 500, "Could not apply moderation action"); return;
        }
        const long long action_id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        if (action == "ban") {
            stmt = prepare("DELETE FROM sessions WHERE user_id=?");
            sqlite3_bind_int64(stmt, 1, target_id);
            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                exec_sql("ROLLBACK");
                error(response, 500, "Could not revoke user sessions"); return;
            }
            sqlite3_finalize(stmt);
            stmt = prepare("UPDATE users SET status='offline' WHERE id=?");
            sqlite3_bind_int64(stmt, 1, target_id);
            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                exec_sql("ROLLBACK");
                error(response, 500, "Could not update user status"); return;
            }
            sqlite3_finalize(stmt);
        }
        exec_sql("COMMIT");
        audit_log(auth.id, "moderation_" + action, "user", target_id, reason);
        success(response, {
            {"id", action_id}, {"targetUserId", target_id}, {"action", action},
            {"reason", reason},
            {"expiresAt", expires_at.empty() ? json(nullptr) : json(expires_at)},
            {"createdAt", created_at}
        }, 201);
    });

    server->Post(R"(/api/v1/admin/moderation/actions/(\d+)/revoke)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_admin(request, response, auth))
            return;
        const long long action_id = std::stoll(request.matches[1]);
        const std::string revoked_at = now_iso();
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "UPDATE moderation_actions SET revoked_at=? WHERE id=? AND revoked_at IS NULL "
            "AND (expires_at IS NULL OR expires_at>?)");
        bind_text(stmt, 1, revoked_at);
        sqlite3_bind_int64(stmt, 2, action_id);
        bind_text(stmt, 3, revoked_at);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not revoke moderation action"); return;
        }
        const bool changed = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (!changed) { error(response, 404, "Active moderation action not found"); return; }
        audit_log(auth.id, "revoke_moderation_action", "moderation_action", action_id);
        success(response, {{"status", "revoked"}, {"revokedAt", revoked_at}});
    });

    server->set_exception_handler([](const httplib::Request&, httplib::Response& response, std::exception_ptr exception) {
        try { std::rethrow_exception(exception); }
        catch (const std::exception& ex) {
            std::cerr << "Request error: " << ex.what() << '\n';
            error(response, 500, "Internal server error");
        }
    });

    std::cout << "Klyro backend listening on "
              << (tls_cert.empty() ? "http://" : "https://") << host << ":" << port << '\n';
    if (!server->listen(host.c_str(), port)) {
        std::cerr << "Failed to start server\n";
        sqlite3_close(db);
        return 1;
    }

    sqlite3_close(db);
    return 0;
}
