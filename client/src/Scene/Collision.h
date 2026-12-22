#pragma once

#include <array>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

#include "Scene/Player.h"

inline glm::mat4 BoxTransform(const Box& box)
{
    const glm::vec3 center = (box.min + box.max) * 0.5f;
    glm::mat4 transform = glm::translate(glm::mat4(1.0f), center);
    transform = glm::rotate(transform, glm::radians(box.rotation.x),
                            glm::vec3(1.0f, 0.0f, 0.0f));
    transform = glm::rotate(transform, glm::radians(box.rotation.y),
                            glm::vec3(0.0f, 1.0f, 0.0f));
    transform = glm::rotate(transform, glm::radians(box.rotation.z),
                            glm::vec3(0.0f, 0.0f, 1.0f));
    return transform;
}

inline std::array<glm::vec3, 3> BoxAxes(const Box& box)
{
    const glm::mat4 transform = BoxTransform(box);
    return {
        glm::normalize(glm::vec3(transform[0])),
        glm::normalize(glm::vec3(transform[1])),
        glm::normalize(glm::vec3(transform[2])),
    };
}

inline glm::vec2 BoxProjection(const Box& box, int worldAxis)
{
    const glm::vec3 center = (box.min + box.max) * 0.5f;
    const glm::vec3 half = (box.max - box.min) * 0.5f;
    glm::vec3 axis(0.0f);
    axis[worldAxis] = 1.0f;
    const std::array<glm::vec3, 3> boxAxes = BoxAxes(box);
    float radius = 0.0f;
    for (int localAxis = 0; localAxis < 3; ++localAxis)
    {
        radius += half[localAxis] *
                  std::abs(glm::dot(axis, boxAxes[localAxis]));
    }
    const float centerProjection = glm::dot(center, axis);
    return {centerProjection - radius, centerProjection + radius};
}

inline bool BoxesOverlap(const Box& a, const Box& b)
{
    const glm::vec3 aCenter = (a.min + a.max) * 0.5f;
    const glm::vec3 bCenter = (b.min + b.max) * 0.5f;
    const glm::vec3 aHalf = (a.max - a.min) * 0.5f;
    const glm::vec3 bHalf = (b.max - b.min) * 0.5f;
    const std::array<glm::vec3, 3> aAxes = BoxAxes(a);
    const std::array<glm::vec3, 3> bAxes = BoxAxes(b);

    std::array<glm::vec3, 15> testAxes;
    for (int axis = 0; axis < 3; ++axis)
    {
        testAxes[axis] = aAxes[axis];
        testAxes[axis + 3] = bAxes[axis];
    }
    int nextAxis = 6;
    for (const glm::vec3& aAxis : aAxes)
    {
        for (const glm::vec3& bAxis : bAxes)
        {
            testAxes[nextAxis++] = glm::cross(aAxis, bAxis);
        }
    }

    const glm::vec3 centerDelta = bCenter - aCenter;
    for (const glm::vec3& testAxis : testAxes)
    {
        const float axisLengthSquared = glm::dot(testAxis, testAxis);
        if (axisLengthSquared < 1e-8f)
            continue;

        const glm::vec3 axis = testAxis / std::sqrt(axisLengthSquared);
        float aRadius = 0.0f;
        float bRadius = 0.0f;
        for (int localAxis = 0; localAxis < 3; ++localAxis)
        {
            aRadius += aHalf[localAxis] *
                       std::abs(glm::dot(axis, aAxes[localAxis]));
            bRadius += bHalf[localAxis] *
                       std::abs(glm::dot(axis, bAxes[localAxis]));
        }
        if (std::abs(glm::dot(centerDelta, axis)) >= aRadius + bRadius)
            return false;
    }
    return true;
}
