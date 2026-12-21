#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include <glm/glm.hpp>

#include "Scene/Player.h"

struct RayHit
{
    bool hit = false;
    float distance = 0.0f;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};   // which way the surface faces
    int boxIndex = -1;                    // which box was hit, or -1 for the ground
};

// Does a ray hit a box? (the "slab" method: find when the ray is inside each pair of box faces)
inline bool RayVsBox(const glm::vec3& origin, const glm::vec3& dir, const Box& box,
                     float& distance, glm::vec3& normal)
{
    float tNear = 0.0f;
    float tFar = std::numeric_limits<float>::max();
    glm::vec3 hitNormal(0.0f);

    for (int axis = 0; axis < 3; ++axis)
    {
        if (std::abs(dir[axis]) < 1e-8f)
        {
            // Ray runs parallel to these faces: it must already be between them
            if (origin[axis] < box.min[axis] || origin[axis] > box.max[axis])
            {
                return false;
            }
            continue;
        }

        float t1 = (box.min[axis] - origin[axis]) / dir[axis];
        float t2 = (box.max[axis] - origin[axis]) / dir[axis];
        float enterSign = -1.0f;   // entering through the min face: the face points the other way
        if (t1 > t2)
        {
            std::swap(t1, t2);
            enterSign = 1.0f;
        }

        if (t1 > tNear)
        {
            tNear = t1;
            hitNormal = glm::vec3(0.0f);
            hitNormal[axis] = enterSign;
        }
        tFar = std::min(tFar, t2);
        if (tNear > tFar)
        {
            return false;
        }
    }

    if (glm::dot(hitNormal, hitNormal) == 0.0f)
    {
        return false;   // the ray started inside the box
    }

    distance = tNear;
    normal = hitNormal;
    return true;
}

// Shoots a ray and returns the nearest thing it hits (a box, or the ground at height 0)
inline RayHit Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                      const std::vector<Box>& boxes, float padding = 0.0f)
{
    RayHit best;
    best.distance = maxDistance;
    glm::vec3 dir = glm::normalize(direction);

    for (size_t i = 0; i < boxes.size(); ++i)
    {
        float distance;
        glm::vec3 normal;
        const Box paddedBox{
            boxes[i].min - glm::vec3(padding),
            boxes[i].max + glm::vec3(padding)
        };
        // turn the ray instead of the box, so rotated boxes still work
        const glm::mat3 axes = BoxAxes(boxes[i]);
        const glm::mat3 back = glm::transpose(axes);
        const glm::vec3 centre = (boxes[i].min + boxes[i].max) * 0.5f;
        if (RayVsBox(centre + back * (origin - centre), back * dir, paddedBox,
                     distance, normal) && distance < best.distance)
        {
            normal = axes * normal;
            best.hit = true;
            best.distance = distance;
            best.normal = normal;
            best.boxIndex = static_cast<int>(i);
        }
    }

    if (dir.y < -1e-6f && origin.y > -padding)
    {
        float distance = (-padding - origin.y) / dir.y;
        if (distance < best.distance)
        {
            best.hit = true;
            best.distance = distance;
            best.normal = glm::vec3(0.0f, 1.0f, 0.0f);
            best.boxIndex = -1;
        }
    }

    best.point = origin + dir * best.distance;
    return best;
}
