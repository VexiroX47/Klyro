#include "Scene/Player.h"
#include "Scene/Raycast.h"

#include <algorithm>

static bool Overlaps(const Box& a, const Box& b)
{
    return a.min.x < b.max.x && a.max.x > b.min.x &&
           a.min.y < b.max.y && a.max.y > b.min.y &&
           a.min.z < b.max.z && a.max.z > b.min.z;
}

Box Player::GetBox() const
{
    return { position - glm::vec3(radius, 0.0f, radius),
             position + glm::vec3(radius, height, radius) };
}

void Player::Update(const PlayerInput& input, float deltaTime, const std::vector<Box>& colliders)
{
    // after a lag spike, don't take one giant step through walls
    deltaTime = std::min(deltaTime, 0.05f);

    camera.Rotate(input.look.x, input.look.y);

    // doesn't change how fast you walk
    glm::vec3 forward = camera.Forward();
    forward.y = 0.0f;
    forward = glm::normalize(forward);
    glm::vec3 right = glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f));

    glm::vec3 wish = forward * input.move.y + right * input.move.x;
    if (glm::length(wish) > 1.0f)
    {
        wish = glm::normalize(wish);   // so walking diagonally is not faster
    }

    float speed = input.sprint ? sprintSpeed : walkSpeed;
    velocity.x = wish.x * speed;
    velocity.z = wish.z * speed;

    // player jumps, then gravity pulls velocity down every frame
    if (onGround && input.jump)
    {
        velocity.y = jumpSpeed;
    }
    velocity.y -= gravity * deltaTime;

    // move one axis at a time so we slide along walls instead of sticking to them
    onGround = false;
    MoveAxis(0, velocity.x * deltaTime, colliders);
    MoveAxis(2, velocity.z * deltaTime, colliders);
    MoveAxis(1, velocity.y * deltaTime, colliders);

    PushOutOfRotated(colliders);

    // the flat ground at height 0
    if (position.y <= 0.0f)
    {
        position.y = 0.0f;
        if (velocity.y < 0.0f) velocity.y = 0.0f;
        onGround = true;
    }

    // Forward() is the direction the camera looks; subtracting it places the camera behind.
    camera.UpdateZoom(deltaTime);
    const glm::vec3 focus = position + glm::vec3(0.0f, eyeHeight, 0.0f);
    constexpr float cameraRadius = 0.2f;
    const glm::vec3 cameraDirection = -camera.Forward();
    const RayHit obstruction = Raycast(
        focus, cameraDirection, camera.CurrentZoomDistance(), colliders, cameraRadius);
    const float cameraDistance = obstruction.hit
        ? std::max(0.05f, obstruction.distance - 0.1f)
        : camera.CurrentZoomDistance();
    camera.position = focus + cameraDirection * cameraDistance;
}

void Player::MoveAxis(int axis, float amount, const std::vector<Box>& colliders)
{
    if (amount == 0.0f)
    {
        return;
    }

    position[axis] += amount;

    for (const Box& box : colliders)
    {
        if (box.rotation != glm::vec3(0.0f) || !Overlaps(GetBox(), box))
        {
            continue;
        }

        if (amount > 0.0f)
        {
            // moving in the and direction: stop at the boxs near face
            position[axis] = (axis == 1) ? box.min.y - height : box.min[axis] - radius;
        }
        else
        {
            // moving in the opposite direction: stop at the boxs far face
            position[axis] = (axis == 1) ? box.max.y : box.max[axis] + radius;
            if (axis == 1)
            {
                onGround = true;   // landed on top of a box
            }
        }
        velocity[axis] = 0.0f;
    }
}


// Rotated boxes: test the player against the box's real faces and edges
// (separating axis test), then push out by the smallest overlap.
void Player::PushOutOfRotated(const std::vector<Box>& colliders)
{
    for (const Box& box : colliders)
    {
        if (box.rotation == glm::vec3(0.0f))
            continue;

        const glm::mat3 axes = BoxAxes(box);
        const glm::vec3 half = (box.max - box.min) * 0.5f;
        const glm::vec3 mine(radius, height * 0.5f, radius);
        const glm::vec3 between =
            position + glm::vec3(0.0f, mine.y, 0.0f) - (box.min + box.max) * 0.5f;

        float depth = 1e9f;
        glm::vec3 normal(0.0f);
        auto touching = [&](glm::vec3 axis)
        {
            if (glm::dot(axis, axis) < 1e-6f)
                return true;
            axis = glm::normalize(axis);
            float reach = glm::dot(mine, glm::abs(axis));
            for (int i = 0; i < 3; ++i)
                reach += half[i] * std::abs(glm::dot(axis, axes[i]));
            const float distance = glm::dot(between, axis);
            const float overlap = reach - std::abs(distance);
            if (overlap < depth)
            {
                depth = overlap;
                normal = distance < 0.0f ? -axis : axis;
            }
            return overlap > 0.0f;
        };

        bool hit = true;
        for (int i = 0; i < 3 && hit; ++i)
        {
            glm::vec3 world(0.0f);
            world[i] = 1.0f;
            hit = touching(world) && touching(axes[i]);
            for (int j = 0; j < 3 && hit; ++j)
                hit = touching(glm::cross(world, axes[j]));
        }
        if (!hit)
            continue;

        if (normal.y > 0.7f)
        {
            // flat enough to stand on: lift straight up so we don't slide
            position.y += depth / normal.y;
            velocity.y = std::max(velocity.y, 0.0f);
            onGround = true;
        }
        else
        {
            position += normal * depth;
            if (normal.y < -0.7f)
                velocity.y = std::min(velocity.y, 0.0f);
        }
    }
}
