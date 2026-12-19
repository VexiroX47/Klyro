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

void Camera::Move(const glm::vec3& input, float deltaTime)
{
    const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
    glm::vec3 forward = Forward();
    glm::vec3 right = glm::normalize(glm::cross(forward, worldUp));

    glm::vec3 direction = right * input.x + worldUp * input.y + forward * input.z;
    position += direction * moveSpeed * deltaTime;
}

glm::mat4 Camera::GetView() const
{
    return glm::lookAt(position, position + Forward(), glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::mat4 Camera::GetProjection(float aspect) const
{
    return glm::perspective(glm::radians(fov), aspect, 0.1f, 500.0f);
}

void Camera::ToggleMode()
{
    if (mode == CameraMode::FirstPerson)
        mode = CameraMode::ThirdPerson;
    else
        mode = CameraMode::FirstPerson;
}

void Camera::Follow(const glm::vec3& target)
{
    // the point the camera is "attached" to: the player's head
    glm::vec3 head = target + glm::vec3(0.0f, eyeHeight, 0.0f);

    if (mode == CameraMode::FirstPerson)
    {
        position = head;
    }
    else
    {
        // step backwards from the head, opposite to where we're looking
        position = head - Forward() * distance;

        // don't let the camera sink below the ground
        position.y = std::max(position.y, 0.3f);
    }
}