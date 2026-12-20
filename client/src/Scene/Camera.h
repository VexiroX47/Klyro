#pragma once

#include <array>
#include <glm/glm.hpp>

class Mesh;
class Shader;

class Character
{
public:
    void Update(const glm::vec3& velocity, float deltaTime, bool onGround);

    void Draw(Shader& shader, Mesh& cube, const glm::vec3& feetPosition) const;
    void DrawDepth(Shader& shader, Mesh& cube, const glm::vec3& feetPosition) const;

private:
    struct Part
    {
        glm::mat4 transform{1.0f};
        glm::vec3 color{1.0f};
        float specStrength = 0.04f;
        float shininess = 16.0f;
    };

    static constexpr std::size_t PartCount = 12;
    std::array<Part, PartCount> BuildParts(const glm::vec3& feetPosition) const;

    float m_FacingYaw = 0.0f;
    float m_WalkPhase = 0.0f;
    float m_WalkBlend = 0.0f;
};
