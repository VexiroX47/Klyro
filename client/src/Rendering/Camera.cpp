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

void Camera::Zoom(float scrollDelta)
{
    // Positive wheel movement zooms in; negative movement zooms out.
    targetZoomDistance -= scrollDelta * zoomStep;
    targetZoomDistance = std::clamp(targetZoomDistance, minZoomDistance, maxZoomDistance);
}

void Camera::Follow(const glm::vec3& target, float deltaTime)
{
    // Exponential smoothing keeps zoom movement consistent across frame rates.
    const float blend = 1.0f - std::exp(-zoomSmoothness * std::max(deltaTime, 0.0f));
    zoomDistance += (targetZoomDistance - zoomDistance) * blend;
    zoomDistance = std::clamp(zoomDistance, minZoomDistance, maxZoomDistance);

    // Place the camera behind the point it is looking at.
    position = target - Forward() * zoomDistance;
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
