#pragma once

#include <glm/glm.hpp>

class Camera
{
public:
    glm::vec3 position{0.0f, 3.0f, 9.0f};
    float yaw = -90.0f;
    float pitch = -15.0f;
    float fov = 70.0f;
    float mouseSensitivity = 0.1f;
    void Rotate(float deltaX, float deltaY);
    glm::vec3 Forward() const;
    glm::mat4 GetView() const;
    glm::mat4 GetProjection(float aspect) const;
};