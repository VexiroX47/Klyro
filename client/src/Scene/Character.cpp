#include "Scene/Character.h"

#include "Rendering/Material.h"
#include "Rendering/Mesh.h"
#include "Rendering/Shader.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace
{
    constexpr float Pi = 3.14159265358979323846f;

    glm::mat4 MakeBox(const glm::mat4& root, const glm::vec3& center, const glm::vec3& size)
    {
        glm::mat4 transform = root * glm::translate(glm::mat4(1.0f), center);
        return glm::scale(transform, size);
    }

    glm::mat4 MakeLimb(const glm::mat4& root,
                       const glm::vec3& pivot,
                       const glm::vec3& size,
                       float swing)
    {
        glm::mat4 transform = root * glm::translate(glm::mat4(1.0f), pivot);
        transform = glm::rotate(transform, swing, glm::vec3(0.0f, 0.0f, 1.0f));
        transform = glm::translate(transform, glm::vec3(0.0f, -size.y * 0.5f, 0.0f));
        return glm::scale(transform, size);
    }
}

void Character::Update(const glm::vec3& velocity, float deltaTime, bool onGround)
{
    const float safeDeltaTime = std::max(0.0f, deltaTime);
    const glm::vec3 planarVelocity(velocity.x, 0.0f, velocity.z);
    const float speed = glm::length(planarVelocity);

    if (speed > 0.15f)
    {
        // The avatar's front points along local -Z.
        const float targetYaw = std::atan2(-planarVelocity.x, -planarVelocity.z);
        const float angleDifference = std::remainder(targetYaw - m_FacingYaw, 2.0f * Pi);
        const float turnBlend = std::clamp(safeDeltaTime * 12.0f, 0.0f, 1.0f);
        m_FacingYaw += angleDifference * turnBlend;
    }

    const float targetWalkBlend = (onGround && speed > 0.15f)
        ? std::clamp(speed / 6.0f, 0.0f, 1.0f)
        : 0.0f;
    const float animationBlend = std::clamp(safeDeltaTime * 10.0f, 0.0f, 1.0f);
    m_WalkBlend += (targetWalkBlend - m_WalkBlend) * animationBlend;

    if (m_WalkBlend > 0.001f)
    {
        m_WalkPhase += safeDeltaTime * (7.0f + speed * 0.55f);
    }
}

std::array<Character::Part, Character::PartCount> Character::BuildParts(
    const glm::vec3& feetPosition) const
{
    const glm::mat4 root = glm::translate(glm::mat4(1.0f), feetPosition) *
                           glm::rotate(glm::mat4(1.0f), m_FacingYaw,
                                       glm::vec3(0.0f, 1.0f, 0.0f));

    const float legSwing = std::sin(m_WalkPhase) * 0.62f * m_WalkBlend;
    const float armSwing = -legSwing * 0.85f;

    std::array<Part, PartCount> parts{};
    std::size_t index = 0;
    auto add = [&](const glm::mat4& transform, const glm::vec3& color,
                   float specStrength = 0.04f, float shininess = 16.0f)
    {
        parts[index++] = { transform, color, specStrength, shininess };
    };

    const glm::vec3 shirtColor(0.12f, 0.38f, 0.88f);
    const glm::vec3 skinColor(0.94f, 0.68f, 0.43f);
    const glm::vec3 pantsColor(0.10f, 0.13f, 0.22f);
    const glm::vec3 shoeColor(0.055f, 0.065f, 0.085f);
    const glm::vec3 faceColor(0.035f, 0.035f, 0.045f);

    // Torso and square head.
    add(MakeBox(root, glm::vec3(0.0f, 1.075f, 0.0f),
                glm::vec3(0.74f, 0.69f, 0.38f)), shirtColor, 0.06f, 20.0f);
    add(MakeBox(root, glm::vec3(0.0f, 1.625f, 0.0f),
                glm::vec3(0.45f, 0.45f, 0.45f)), skinColor, 0.02f, 10.0f);

    // Arms rotate around their shoulders; the legs rotate around their hips.
    add(MakeLimb(root, glm::vec3(-0.49f, 1.385f, 0.0f),
                 glm::vec3(0.25f, 0.65f, 0.31f), armSwing), skinColor, 0.02f, 10.0f);
    add(MakeLimb(root, glm::vec3(0.49f, 1.385f, 0.0f),
                 glm::vec3(0.25f, 0.65f, 0.31f), -armSwing), skinColor, 0.02f, 10.0f);
    add(MakeLimb(root, glm::vec3(-0.19f, 0.735f, 0.0f),
                 glm::vec3(0.31f, 0.73f, 0.34f), legSwing), pantsColor, 0.03f, 14.0f);
    add(MakeLimb(root, glm::vec3(0.19f, 0.735f, 0.0f),
                 glm::vec3(0.31f, 0.73f, 0.34f), -legSwing), pantsColor, 0.03f, 14.0f);

    // Simple block shoes follow the same leg swing.
    add(MakeLimb(root, glm::vec3(-0.19f, 0.105f, -0.025f),
                 glm::vec3(0.32f, 0.16f, 0.43f), legSwing), shoeColor, 0.05f, 18.0f);
    add(MakeLimb(root, glm::vec3(0.19f, 0.105f, -0.025f),
                 glm::vec3(0.32f, 0.16f, 0.43f), -legSwing), shoeColor, 0.05f, 18.0f);

    // Tiny dark cubes on the front (-Z) of the head create a simple face.
    add(MakeBox(root, glm::vec3(-0.105f, 1.675f, -0.231f),
                glm::vec3(0.055f, 0.065f, 0.025f)), faceColor, 0.0f, 4.0f);
    add(MakeBox(root, glm::vec3(0.105f, 1.675f, -0.231f),
                glm::vec3(0.055f, 0.065f, 0.025f)), faceColor, 0.0f, 4.0f);
    add(MakeBox(root, glm::vec3(0.0f, 1.535f, -0.232f),
                glm::vec3(0.14f, 0.028f, 0.025f)), faceColor, 0.0f, 4.0f);

    // A narrow collar gives the shirt/head join a cleaner block-avatar shape.
    add(MakeBox(root, glm::vec3(0.0f, 1.435f, -0.005f),
                glm::vec3(0.22f, 0.075f, 0.24f)), shirtColor, 0.03f, 12.0f);

    return parts;
}

void Character::Draw(Shader& shader, Mesh& cube, const glm::vec3& feetPosition) const
{
    for (const Part& part : BuildParts(feetPosition))
    {
        Material material;
        material.color = part.color;
        material.specStrength = part.specStrength;
        material.shininess = part.shininess;
        material.Apply(shader);

        shader.SetMat4("model", part.transform);
        cube.Draw();
    }
}

void Character::DrawDepth(Shader& shader, Mesh& cube, const glm::vec3& feetPosition) const
{
    for (const Part& part : BuildParts(feetPosition))
    {
        shader.SetMat4("model", part.transform);
        cube.Draw();
    }
}
