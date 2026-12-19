#pragma once
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct GameInfo
{
    long long id = 0;
    std::string name;
    long long playing = 0;
    long long visits = 0;
};

class ApiClient
{
public:
    ApiClient(std::string host, int port) : m_Host(std::move(host)), m_Port(port) {}

    // Blocking call. Run it on a background thread, never on the render thread.
    std::vector<GameInfo> FetchGames(const std::string& search = "") const
    {
        std::vector<GameInfo> games;

        httplib::Client http(m_Host, m_Port);
        http.set_connection_timeout(3);

        httplib::Params params{ {"limit", "30"}, {"search", search} };
        auto res = http.Get("/api/v1/games", params, httplib::Headers{});
        if (!res || res->status != 200)
            return games;                       // server down -> empty list

        auto json = nlohmann::json::parse(res->body, nullptr, false);
        if (json.is_discarded() || !json.contains("games"))
            return games;

        for (const auto& g : json["games"])
        {
          GameInfo info;
          info.id      = g.value("id", 0LL);
          info.name    = g.value("name", "");
          info.playing = g.value("playing", 0LL);
          info.visits  = g.value("visits", 0LL);
          games.push_back(info);
        }
      return games;
    }

private:
  std::string m_Host;
  int m_Port;
};
