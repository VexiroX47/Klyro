#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

struct StudioPart
{
    std::string name;
    glm::vec3 position{0.0f};
    glm::vec3 size{1.0f};
    glm::vec3 rotation{0.0f};
    glm::vec3 color{0.25f, 0.62f, 0.9f};
    std::string kind = "Part";
    int damage = 0;
};

struct StudioProject
{
    std::string name = "Untitled Studio Game";
    std::string description;
    std::string script;
    long long publishedGameId = 0;
    std::vector<StudioPart> parts;

    nlohmann::json ToJson() const;
    static bool FromJson(const nlohmann::json& data, StudioProject& project,
                         std::string& error);
};

StudioProject CreateDefaultStudioProject();
StudioProject CreateObbyTutorialProject();
StudioProject CreateRacingTemplateProject();
StudioProject CreateShowcaseTemplateProject();
bool SaveStudioProjectLocally(const StudioProject& project, std::string& error);
bool LoadStudioProjectLocally(const std::string& name, StudioProject& project,
                              std::string& error);
