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
    int graphicsQuality = 1;
    bool effectsEnabled = true;
    bool chatEnabled = true;
    float masterVolume = 1.0f;
    float effectsVolume = 1.0f;
    float musicVolume = 0.8f;

    nlohmann::json ToJson() const;
    static bool FromJson(const nlohmann::json& data, ClientSettings& settings,
                         std::string& error);
};

bool LoadClientSettings(ClientSettings& settings, std::string& error);
bool SaveClientSettings(const ClientSettings& settings, std::string& error);
