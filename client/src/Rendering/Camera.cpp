#include "Camera.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

void Camera::Rotate(float deltaX, float deltaY)
{
    yaw += deltaX * mouseSensitivity;
    pitch -= deltaY * mouseSensitivity;
    pitch = std::clamp(pitch, -89.0f, 89.0f);
}

glm::vec3 Camera::Forward() const
{
    float yawRad = glm::radians(yaw);
    float pitchRad = glm::radians(pitch);
    return glm::normalize(glm::vec3(
        std::cos(yawRad) * std::cos(pitchRad),
        std::sin(pitchRad),
        std::sin(yawRad) * std::cos(pitchRad)));
}

glm::mat4 Camera::GetView() const
{
    return glm::lookAt(position, position + Forward(), glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::mat4 Camera::GetProjection(float aspect) const
{
    return glm::perspective(glm::radians(fov), aspect, 0.1f, 500.0f);
}
