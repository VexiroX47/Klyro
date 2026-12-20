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

    // Camera distance is smoothed toward targetZoomDistance.
    float zoomDistance = 6.0f;
    float targetZoomDistance = 6.0f;
    float minZoomDistance = 0.0f;
    float maxZoomDistance = 16.0f;
    float zoomStep = 1.25f;
    float zoomSmoothness = 12.0f;

    void Rotate(float deltaX, float deltaY);
    void Zoom(float scrollDelta);
    void Follow(const glm::vec3& target, float deltaTime);
    glm::vec3 Forward() const;
    glm::mat4 GetView() const;
    glm::mat4 GetProjection(float aspect) const;
};
