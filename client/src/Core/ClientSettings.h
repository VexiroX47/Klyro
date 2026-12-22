#pragma once

#include <nlohmann/json.hpp>

#include <string>

struct ClientSettings
{
    float mouseSensitivity = 0.10f;
    float fieldOfView = 70.0f;
    bool shiftLockEnabled = false;
    int moveForwardKey = 'W';
    int moveBackwardKey = 'S';
    int moveLeftKey = 'A';
    int moveRightKey = 'D';
    int jumpKey = 32;
    int sprintKey = 340;

    nlohmann::json ToJson() const;
    static bool FromJson(const nlohmann::json& data, ClientSettings& settings,
                         std::string& error);
};

bool LoadClientSettings(ClientSettings& settings, std::string& error);
bool SaveClientSettings(const ClientSettings& settings, std::string& error);
