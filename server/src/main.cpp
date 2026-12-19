#include <httplib.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <openssl/sha.h>
#include <openssl/rand.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using json = nlohmann::json;

namespace {

std::mutex database_mutex;
sqlite3* db = nullptr;

std::string now_iso() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_r(&time, &tm);
    std::ostringstream out;
    out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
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
            status TEXT NOT NULL DEFAULT 'offline',
            balance INTEGER NOT NULL DEFAULT 0,
            role TEXT NOT NULL DEFAULT 'user',
            created_at TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS sessions (
            token TEXT PRIMARY KEY,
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
    )SQL");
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
        if (sqlite3_column_type(stmt, static_cast<int>(i)) == SQLITE_INTEGER)
            row[columns[i]] = sqlite3_column_int64(stmt, static_cast<int>(i));
        else
            row[columns[i]] = column_text(stmt, static_cast<int>(i));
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
    sqlite3_stmt* stmt = prepare(
        "SELECT u.id, u.username, u.role FROM sessions s "
        "JOIN users u ON u.id=s.user_id "
        "WHERE s.token=? AND s.expires_at > ?");
    bind_text(stmt, 1, token);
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
    for (char c : username)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-')
            return false;
    return true;
}

json public_user(long long id) {
    sqlite3_stmt* stmt = prepare(
        "SELECT id, username, display_name, bio, status, balance, role, created_at "
        "FROM users WHERE id=?");
    sqlite3_bind_int64(stmt, 1, id);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return nullptr;
    }
    json user = row_object(stmt, {"id", "username", "displayName", "bio", "status", "balance", "role", "createdAt"});
    sqlite3_finalize(stmt);
    return user;
}

json game_object(sqlite3_stmt* stmt) {
    return row_object(stmt, {
        "id", "ownerId", "name", "description", "genre", "isPrivate",
        "maxPlayers", "visits", "playing", "iconUrl", "placeUrl", "createdAt", "updatedAt"
    });
}

} // namespace

int main(int argc, char** argv) {
    std::string database = "data/klyro.sqlite";
    std::string host = "0.0.0.0";
    int port = 8080;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--port" && i + 1 < argc)
            port = std::stoi(argv[++i]);
        else if (arg == "--host" && i + 1 < argc)
            host = argv[++i];
        else if (arg == "--database" && i + 1 < argc)
            database = argv[++i];
        else if (arg == "--help") {
            std::cout << "Usage: klyro-backend [--host 0.0.0.0] [--port 8080] [--database data/klyro.sqlite]\n";
            return 0;
        }
    }

    try {
        initialize_database(database);
    } catch (const std::exception& exception) {
        std::cerr << "Database initialization failed: " << exception.what() << '\n';
        return 1;
    }

    httplib::Server server;
    server.set_mount_point("/", "./public");
    server.set_keep_alive_max_count(100);

    server.Get("/health", [](const httplib::Request&, httplib::Response& response) {
        success(response, {{"status", "ok"}, {"service", "klyro-backend"}, {"time", now_iso()}});
    });

    server.Get("/", [](const httplib::Request&, httplib::Response& response) {
        success(response, {
            {"name", "Klyro Backend"},
            {"version", "1.0.0"},
            {"docs", "/api/v1"}
        });
    });

    server.Get("/api/v1", [](const httplib::Request&, httplib::Response& response) {
        success(response, {
            {"auth", {"/api/v1/auth/signup", "/api/v1/auth/login", "/api/v1/auth/logout"}},
            {"users", "/api/v1/users"},
            {"games", "/api/v1/games"},
            {"assets", "/api/v1/assets"},
            {"friends", "/api/v1/friends"},
            {"groups", "/api/v1/groups"},
            {"messages", "/api/v1/messages"},
            {"economy", "/api/v1/economy"},
            {"moderation", "/api/v1/reports"}
        });
    });

    server.Post("/api/v1/auth/signup", [](const httplib::Request& request, httplib::Response& response) {
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }

        if (!body.contains("username") || !body.contains("password"))
            { error(response, 400, "username and password are required"); return; }
        const std::string username = body["username"].get<std::string>();
        const std::string password = body["password"].get<std::string>();
        if (!valid_username(username)) { error(response, 400, "Invalid username"); return; }
        if (password.size() < 8 || password.size() > 128) { error(response, 400, "Password must be 8-128 characters"); return; }

        std::lock_guard<std::mutex> lock(database_mutex);
        const std::string salt = random_hex(16);
        const std::string hash = sha256(salt + password);
        const std::string display_name = body.value("displayName", username);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO users(username, display_name, password_salt, password_hash, bio, created_at) "
            "VALUES(?, ?, ?, ?, '', ?)");
        bind_text(stmt, 1, username);
        bind_text(stmt, 2, display_name);
        bind_text(stmt, 3, salt);
        bind_text(stmt, 4, hash);
        bind_text(stmt, 5, now_iso());
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            std::string message = std::string(sqlite3_errmsg(db)).find("UNIQUE") != std::string::npos
                ? "Username already exists" : "Could not create user";
            sqlite3_finalize(stmt);
            error(response, 409, message);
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

    server.Post("/api/v1/auth/login", [](const httplib::Request& request, httplib::Response& response) {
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
            error(response, 401, "Invalid credentials");
            return;
        }
        long long id = sqlite3_column_int64(stmt, 0);
        std::string salt = column_text(stmt, 1);
        std::string expected = column_text(stmt, 2);
        std::string role = column_text(stmt, 3);
        sqlite3_finalize(stmt);
        if (sha256(salt + password) != expected) {
            error(response, 401, "Invalid credentials");
            return;
        }

        const std::string token = random_hex(32);
        const std::string now = now_iso();
        // Sessions are valid for 30 days.
        std::time_t expires = std::time(nullptr) + 30 * 24 * 60 * 60;
        std::tm tm{};
        gmtime_r(&expires, &tm);
        std::ostringstream expires_out;
        expires_out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
        stmt = prepare("INSERT INTO sessions(token, user_id, expires_at, created_at) VALUES(?, ?, ?, ?)");
        bind_text(stmt, 1, token);
        sqlite3_bind_int64(stmt, 2, id);
        bind_text(stmt, 3, expires_out.str());
        bind_text(stmt, 4, now);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            error(response, 500, "Could not create session");
            return;
        }
        sqlite3_finalize(stmt);
        exec_sql("UPDATE users SET status='online' WHERE id=" + std::to_string(id));
        json result = public_user(id);
        result["token"] = token;
        result["role"] = role;
        success(response, result);
    });

    server.Post("/api/v1/auth/logout", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser user;
        if (!require_auth(request, response, user))
            return;
        std::lock_guard<std::mutex> lock(database_mutex);
        const auto auth = request.get_header_value("Authorization");
        sqlite3_stmt* stmt = prepare("DELETE FROM sessions WHERE token=?");
        bind_text(stmt, 1, auth.substr(7));
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        exec_sql("UPDATE users SET status='offline' WHERE id=" + std::to_string(user.id));
        success(response, {{"message", "Logged out"}});
    });

    server.Get("/api/v1/users/me", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser user;
        if (!require_auth(request, response, user))
            return;
        json result = public_user(user.id);
        if (result.is_null()) { error(response, 404, "User not found"); return; }
        success(response, result);
    });

    server.Get("/api/v1/users", [](const httplib::Request& request, httplib::Response& response) {
        const std::string search = request.has_param("search") ? request.get_param_value("search") : "";
        int limit = std::min(100, std::max(1, std::stoi(request.has_param("limit") ? request.get_param_value("limit") : "20")));
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, username, display_name, bio, status, balance, role, created_at "
            "FROM users WHERE username LIKE ? COLLATE NOCASE OR display_name LIKE ? COLLATE NOCASE "
            "LIMIT ?");
        std::string pattern = "%" + search + "%";
        bind_text(stmt, 1, pattern);
        bind_text(stmt, 2, pattern);
        sqlite3_bind_int(stmt, 3, limit);
        json users = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            users.push_back(row_object(stmt, {"id", "username", "displayName", "bio", "status", "balance", "role", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"users", users}});
    });

    server.Get(R"(/api/v1/users/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        const long long id = std::stoll(request.matches[1]);
        json user = public_user(id);
        if (user.is_null()) { error(response, 404, "User not found"); return; }
        success(response, user);
    });

    server.Patch(R"(/api/v1/users/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        if (auth.id != id && auth.role != "admin") { error(response, 403, "Cannot modify this user"); return; }
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        std::lock_guard<std::mutex> lock(database_mutex);
        if (body.contains("displayName")) {
            sqlite3_stmt* stmt = prepare("UPDATE users SET display_name=? WHERE id=?");
            bind_text(stmt, 1, body["displayName"].get<std::string>());
            sqlite3_bind_int64(stmt, 2, id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
        if (body.contains("bio")) {
            sqlite3_stmt* stmt = prepare("UPDATE users SET bio=? WHERE id=?");
            bind_text(stmt, 1, body["bio"].get<std::string>());
            sqlite3_bind_int64(stmt, 2, id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
        success(response, public_user(id));
    });

    server.Get("/api/v1/games", [](const httplib::Request& request, httplib::Response& response) {
        const std::string search = request.has_param("search") ? request.get_param_value("search") : "";
        int limit = std::min(100, std::max(1, std::stoi(request.has_param("limit") ? request.get_param_value("limit") : "20")));
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, owner_id, name, description, genre, is_private, max_players, visits, playing, "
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

    server.Post("/api/v1/games", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("name") || body["name"].get<std::string>().empty()) {
            error(response, 400, "name is required"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        const std::string now = now_iso();
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO games(owner_id, name, description, genre, is_private, max_players, icon_url, place_url, created_at, updated_at) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, body["name"].get<std::string>());
        bind_text(stmt, 3, body.value("description", ""));
        bind_text(stmt, 4, body.value("genre", "All"));
        sqlite3_bind_int(stmt, 5, body.value("isPrivate", false) ? 1 : 0);
        sqlite3_bind_int(stmt, 6, body.value("maxPlayers", 50));
        bind_text(stmt, 7, body.value("iconUrl", ""));
        bind_text(stmt, 8, body.value("placeUrl", ""));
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

    server.Get(R"(/api/v1/games/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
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
        json game = game_object(stmt);
        sqlite3_finalize(stmt);
        success(response, game);
    });

    server.Post(R"(/api/v1/games/(\d+)/visit)", [](const httplib::Request& request, httplib::Response& response) {
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare("UPDATE games SET visits=visits+1 WHERE id=?");
        sqlite3_bind_int64(stmt, 1, id);
        sqlite3_step(stmt);
        bool found = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (!found) { error(response, 404, "Game not found"); return; }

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

    server.Delete(R"(/api/v1/games/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* owner = prepare("SELECT owner_id FROM games WHERE id=?");
        sqlite3_bind_int64(owner, 1, id);
        if (sqlite3_step(owner) != SQLITE_ROW) {
            sqlite3_finalize(owner);
            error(response, 404, "Game not found");
            return;
        }
        long long owner_id = sqlite3_column_int64(owner, 0);
        sqlite3_finalize(owner);
        if (auth.id != owner_id && auth.role != "admin") { error(response, 403, "Cannot delete this game"); return; }
        sqlite3_stmt* stmt = prepare("DELETE FROM games WHERE id=?");
        sqlite3_bind_int64(stmt, 1, id);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        success(response, {{"message", "Game deleted"}});
    });

    server.Post("/api/v1/assets", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("name") || !body.contains("assetType")) {
            error(response, 400, "name and assetType are required"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO assets(creator_id, name, description, asset_type, content_url, price, state, created_at) "
            "VALUES(?, ?, ?, ?, ?, ?, 'pending', ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, body["name"].get<std::string>());
        bind_text(stmt, 3, body.value("description", ""));
        bind_text(stmt, 4, body["assetType"].get<std::string>());
        bind_text(stmt, 5, body.value("contentUrl", ""));
        sqlite3_bind_int(stmt, 6, body.value("price", 0));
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

    server.Get("/api/v1/assets", [](const httplib::Request& request, httplib::Response& response) {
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

    server.Post(R"(/api/v1/assets/(\d+)/purchase)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long asset_id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        exec_sql("BEGIN");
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
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        stmt = prepare("INSERT INTO inventory(user_id, asset_id, acquired_at) VALUES(?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, asset_id);
        bind_text(stmt, 3, now_iso());
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        stmt = prepare("INSERT INTO transactions(user_id, amount, kind, reference, created_at) VALUES(?, ?, 'purchase', ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, -price);
        bind_text(stmt, 3, std::to_string(asset_id));
        bind_text(stmt, 4, now_iso());
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        exec_sql("COMMIT");
        success(response, {{"message", "Asset purchased"}});
    });

    server.Get("/api/v1/inventory", [](const httplib::Request& request, httplib::Response& response) {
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

    server.Post(R"(/api/v1/friends/(\d+))", [](const httplib::Request& request, httplib::Response& response) {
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
        const std::string now = now_iso();
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO friendships(requester_id, addressee_id, status, created_at, updated_at) "
            "VALUES(?, ?, 'pending', ?, ?) "
            "ON CONFLICT(requester_id, addressee_id) DO UPDATE SET status='pending', updated_at=excluded.updated_at");
        sqlite3_bind_int64(stmt, 1, auth.id);
        sqlite3_bind_int64(stmt, 2, addressee);
        bind_text(stmt, 3, now);
        bind_text(stmt, 4, now);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        success(response, {{"status", "pending"}}, 201);
    });

    server.Post(R"(/api/v1/friends/(\d+)/accept)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long requester = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "UPDATE friendships SET status='accepted', updated_at=? WHERE requester_id=? AND addressee_id=?");
        bind_text(stmt, 1, now_iso());
        sqlite3_bind_int64(stmt, 2, requester);
        sqlite3_bind_int64(stmt, 3, auth.id);
        sqlite3_step(stmt);
        bool found = sqlite3_changes(db) > 0;
        sqlite3_finalize(stmt);
        if (!found) { error(response, 404, "Friend request not found"); return; }
        success(response, {{"status", "accepted"}});
    });

    server.Get("/api/v1/friends", [](const httplib::Request& request, httplib::Response& response) {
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

    server.Post("/api/v1/groups", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("name")) { error(response, 400, "name is required"); return; }
        std::lock_guard<std::mutex> lock(database_mutex);
        const std::string now = now_iso();
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO groups_table(owner_id, name, description, member_count, created_at) VALUES(?, ?, ?, 1, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, body["name"].get<std::string>());
        bind_text(stmt, 3, body.value("description", ""));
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

    server.Get("/api/v1/groups", [](const httplib::Request&, httplib::Response& response) {
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "SELECT id, owner_id, name, description, member_count, created_at FROM groups_table ORDER BY member_count DESC");
        json groups = json::array();
        while (sqlite3_step(stmt) == SQLITE_ROW)
            groups.push_back(row_object(stmt, {"id", "ownerId", "name", "description", "memberCount", "createdAt"}));
        sqlite3_finalize(stmt);
        success(response, {{"groups", groups}});
    });

    server.Post(R"(/api/v1/groups/(\d+)/join)", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const long long group_id = std::stoll(request.matches[1]);
        std::lock_guard<std::mutex> lock(database_mutex);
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

    server.Post("/api/v1/messages", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("body") || body["body"].get<std::string>().empty()) {
            error(response, 400, "body is required"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO messages(sender_id, recipient_id, channel, body, created_at) VALUES(?, ?, ?, ?, ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        if (body.contains("recipientId") && !body["recipientId"].is_null())
            sqlite3_bind_int64(stmt, 2, body["recipientId"].get<long long>());
        else
            sqlite3_bind_null(stmt, 2);
        bind_text(stmt, 3, body.value("channel", "global"));
        bind_text(stmt, 4, body["body"].get<std::string>());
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

    server.Get("/api/v1/messages", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        const std::string channel = request.has_param("channel") ? request.get_param_value("channel") : "global";
        std::lock_guard<std::mutex> lock(database_mutex);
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

    server.Get("/api/v1/economy", [](const httplib::Request& request, httplib::Response& response) {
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

    server.Post("/api/v1/reports", [](const httplib::Request& request, httplib::Response& response) {
        AuthUser auth;
        if (!require_auth(request, response, auth))
            return;
        json body;
        try { body = json::parse(request.body); }
        catch (...) { error(response, 400, "Invalid JSON"); return; }
        if (!body.contains("targetType") || !body.contains("targetId") || !body.contains("reason")) {
            error(response, 400, "targetType, targetId, and reason are required"); return;
        }
        std::lock_guard<std::mutex> lock(database_mutex);
        sqlite3_stmt* stmt = prepare(
            "INSERT INTO reports(reporter_id, target_type, target_id, reason, status, created_at) "
            "VALUES(?, ?, ?, ?, 'open', ?)");
        sqlite3_bind_int64(stmt, 1, auth.id);
        bind_text(stmt, 2, body["targetType"].get<std::string>());
        sqlite3_bind_int64(stmt, 3, body["targetId"].get<long long>());
        bind_text(stmt, 4, body["reason"].get<std::string>());
        bind_text(stmt, 5, now_iso());
        sqlite3_step(stmt);
        long long id = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(stmt);
        success(response, {{"id", id}, {"status", "open"}}, 201);
    });

    server.Get("/api/v1/admin/reports", [](const httplib::Request& request, httplib::Response& response) {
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

    server.Post("/api/v1/admin/reports/resolve", [](const httplib::Request& request, httplib::Response& response) {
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
        success(response, {{"status", "resolved"}});
    });

    server.set_exception_handler([](const httplib::Request&, httplib::Response& response, std::exception_ptr exception) {
        try { std::rethrow_exception(exception); }
        catch (const std::exception& ex) {
            std::cerr << "Request error: " << ex.what() << '\n';
            error(response, 500, "Internal server error");
        }
    });

    std::cout << "Klyro backend listening on http://" << host << ":" << port << '\n';
    if (!server.listen(host.c_str(), port)) {
        std::cerr << "Failed to start server\n";
        sqlite3_close(db);
        return 1;
    }

    sqlite3_close(db);
    return 0;
}
