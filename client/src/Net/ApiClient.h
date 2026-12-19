#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct KlyroUser
{
    long long id = 0;
    std::string username;
    std::string displayName;
    std::string bio;
    std::string role;
    long long balance = 0;
};

struct KlyroGame
{
    long long id = 0;
    std::string name;
    std::string description;
    std::string genre;
    long long visits = 0;
    long long playing = 0;
};

struct ApiResult
{
    bool ok = false;
    int status = 0;
    std::string message;
    nlohmann::json data = nlohmann::json::object();
};

class ApiClient
{
public:
    ApiClient(std::string host, int port);

    ApiResult Login(const std::string& username, const std::string& password);
    ApiResult Signup(const std::string& username, const std::string& password,
                     const std::string& displayName);
    ApiResult Logout();
    ApiResult FetchMe();
    ApiResult FetchGames();
    ApiResult FetchInventory();
    ApiResult FetchFriends();
    ApiResult FetchGroups();
    ApiResult FetchMessages();
    ApiResult FetchEconomy();
    ApiResult UpdateProfile(const std::string& displayName, const std::string& bio);
    ApiResult CreateGame(const std::string& name, const std::string& description);

    bool IsLoggedIn() const { return !m_Token.empty(); }
    const std::string& Token() const { return m_Token; }
    const KlyroUser& CurrentUser() const { return m_CurrentUser; }
    const std::vector<KlyroGame>& Games() const { return m_Games; }

private:
    ApiResult Request(const char* method, const std::string& path,
                      const nlohmann::json& body = nlohmann::json::object(),
                      bool authenticated = false);
    void ParseUser(const nlohmann::json& data);

    std::string m_Host;
    int m_Port;
    bool m_SSL = false;
    std::string m_Token;
    KlyroUser m_CurrentUser;
    std::vector<KlyroGame> m_Games;
};
