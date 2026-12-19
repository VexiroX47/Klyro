#pragma once

#include <glm/glm.hpp>

enum class CameraMode
{
    FirstPerson,
    ThirdPerson
};

class Camera
{
public:
    glm::vec3 position{0.0f, 3.0f, 9.0f};
    float yaw = -90.0f;
    float pitch = -15.0f;
    float fov = 70.0f;
    float moveSpeed = 8.0f;
    float mouseSensitivity = 0.1f;


    CameraMode mode = CameraMode::FirstPerson;
    float distance = 6.0f;   // how far behind the player in third-person
    float eyeHeight = 1.6f;  // how far above the players feet the "eyes" are

    void Rotate(float deltaX, float deltaY);
    void Move(const glm::vec3& input, float deltaTime);

    void Follow(const glm::vec3& target);   // place the camera relative to a target
    void ToggleMode();                      // switch first <-> third person

    glm::vec3 Forward() const;
    glm::mat4 GetView() const;
    glm::mat4 GetProjection(float aspect) const;
};