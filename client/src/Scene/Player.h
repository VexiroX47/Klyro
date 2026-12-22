#pragma once

#include <vector>
#include <glm/glm.hpp>
#include "Rendering/Camera.h"

struct Box
{
    glm::vec3 min;
    glm::vec3 max;
    glm::vec3 rotation{0.0f};
};

struct PlayerInput
{
    glm::vec2 move{0.0f}; // x = right, y = forward
    glm::vec2 look{0.0f}; // this is mouse movement
    bool jump = false;
    bool sprint = false;
};

class Player
{
public:
    Camera camera; // looks out of the player's eyes
    glm::vec3 position{0.0f, 0.0f, 9.0f}; // the players feet
    glm::vec3 velocity{0.0f};
    bool onGround = false;

    float radius = 0.4f;
    float height = 1.8f;
    float eyeHeight = 1.65f;
    float walkSpeed = 6.0f;
    float sprintSpeed = 10.0f;
    float jumpSpeed = 8.0f;
    float gravity = 24.0f;

    void Update(const PlayerInput& input, float deltaTime, const std::vector<Box>& colliders);

private:
    Box GetBox() const;
    void MoveAxis(int axis, float amount, const std::vector<Box>& colliders);
};