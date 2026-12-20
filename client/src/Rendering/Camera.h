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

    // Third-person camera distance. The wheel changes the target distance;
    // UpdateZoom() eases the camera towards it so zooming feels smooth.
    float zoomDistance = 7.0f;
    float targetZoomDistance = 7.0f;
    float minZoomDistance = 0.0f;
    float maxZoomDistance = 16.0f;
    float zoomStep = 1.25f;
    float zoomSmoothness = 12.0f;

    void Rotate(float deltaX, float deltaY);
    void AddZoom(float scrollAmount);
    void UpdateZoom(float deltaTime);
    float CurrentZoomDistance() const;

    glm::vec3 Forward() const;
    glm::mat4 GetView() const;
    glm::mat4 GetProjection(float aspect) const;
};
