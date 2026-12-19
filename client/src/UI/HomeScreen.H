#pragma once 
#include "Net/ApiClient.h"
#include <future>
#include <optional>
#include <vector>

class HomeScreen
{
public: 
  explicit HomeScreen(ApiClient api);
// call once per frame
  std::optional<GameInfo> Draw(float width, float height);
// returns the game when the player clicked once

  void Refresh();

private:
  ApiClient m_Api;
  std::vector<GameInfo> m_Games;
  std::future<std::vector<GameInfo>> m_Pending;
  bool m_Loading = false;
};
