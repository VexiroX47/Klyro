#pragma once

#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include "Rendering/Camera.h"

struct Box
{
    glm::vec3 min;
    glm::vec3 max;
    glm::vec3 rotation{0.0f}; // degrees, turned around the box's centre
};

inline glm::mat3 BoxAxes(const Box& box)
{
    glm::mat4 m(1.0f);
    m = glm::rotate(m, glm::radians(box.rotation.x), glm::vec3(1, 0, 0));
    m = glm::rotate(m, glm::radians(box.rotation.y), glm::vec3(0, 1, 0));
    m = glm::rotate(m, glm::radians(box.rotation.z), glm::vec3(0, 0, 1));
    return glm::mat3(m);
}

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
    void PushOutOfRotated(const std::vector<Box>& colliders);
    void MoveAxis(int axis, float amount, const std::vector<Box>& colliders);
};
