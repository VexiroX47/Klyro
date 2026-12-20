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

void Camera::AddZoom(float scrollAmount)
{
    if (scrollAmount == 0.0f)
    {
        return;
    }

    // Positive wheel movement means scroll up, which moves the camera closer.
    targetZoomDistance = std::clamp(
        targetZoomDistance - scrollAmount * zoomStep,
        minZoomDistance,
        maxZoomDistance);
}

void Camera::UpdateZoom(float deltaTime)
{
    const float safeDeltaTime = std::max(0.0f, deltaTime);
    const float blend = std::clamp(safeDeltaTime * zoomSmoothness, 0.0f, 1.0f);
    zoomDistance += (targetZoomDistance - zoomDistance) * blend;

    if (std::abs(targetZoomDistance - zoomDistance) < 0.001f)
    {
        zoomDistance = targetZoomDistance;
    }
}

float Camera::CurrentZoomDistance() const
{
    return zoomDistance;
}

glm::vec3 Camera::Forward() const
{
    const float yawRad = glm::radians(yaw);
    const float pitchRad = glm::radians(pitch);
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
