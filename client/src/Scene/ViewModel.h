#pragma once

#include <glad/glad.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "Rendering/Material.h"
#include "Rendering/Mesh.h"
#include "Rendering/Model.h"
#include "Rendering/Shader.h"
#include "Scene/Gun.h"

// What the player sees in front of the camera: the gun, the blocky hands holding it,
// and all of their animation.
class ViewModel
{
public:
    // The gun's moving parts (lower-case, part of their node names inside the .glb)
    std::string slideNode = "slide_173";
    std::string magazineNode = "magazine_222";
    float slideTravel = 0.17f;       // how far the slide moves back, in the model's own units
    float magazineFall = 1.6f;       // how far the magazine drops out, in the model's own units

    float gunLength = 0.40f;         // how long the gun is when held, in world units
    float gunYawDegrees = 0.0f;      // spins the model if its barrel doesn't point away from you
    float fill = 0.9f;               // extra self-lighting so dark textures stay readable

    glm::vec3 skinColor{0.86f, 0.64f, 0.50f};
    glm::vec3 sleeveColor{0.10f, 0.62f, 0.62f};

    ViewModel(const std::string& assetDir, const std::string& gunFile)
    {
        m_Gun = Model::Load(assetDir + "/Models/" + gunFile);
        if (m_Gun)
        {
            m_Min = m_Gun->GetMin();
            m_Max = m_Gun->GetMax();
        }
        else
        {
            std::cout << "No gun model found (" << gunFile << "), using a placeholder.\n";
        }
    }

    // Call every frame with the mouse movement: the gun lags a little behind when you turn
    void Update(float deltaTime, const glm::vec2& look)
    {
        glm::vec2 target(-look.x * 0.0009f, look.y * 0.0009f);
        target = glm::clamp(target, glm::vec2(-0.035f), glm::vec2(0.035f));

        float blend = 1.0f - std::exp(-10.0f * deltaTime);
        m_Sway += (target - m_Sway) * blend;
    }

    void Draw(const Shader& shader, const glm::mat4& view, const Gun& gun,
              const glm::vec3& bob, const Mesh& cube) const
    {
        // Wipe the depth buffer so the gun and hands can never poke into walls
        glClear(GL_DEPTH_BUFFER_BIT);
        shader.SetFloat("fill", fill);

        const bool reloading = gun.IsReloading();
        const float p = gun.ReloadProgress();     // 0..1 through the reload (0 when not reloading)
        const float recoil = gun.Recoil();

        // --- The reload timeline: each of these is a number that changes with p ---
        // The gun cants toward you for the whole reload, then settles back
        float tilt = reloading ? Smooth(0.0f, 0.14f, p) * (1.0f - Smooth(0.78f, 0.97f, p)) : 0.0f;
        // A little downward jolt as the new magazine is slapped home
        float slap = reloading ? Smooth(0.72f, 0.75f, p) * (1.0f - Smooth(0.75f, 0.80f, p)) : 0.0f;
        // The right thumb presses the magazine release
        float thumbPress = reloading ? Smooth(0.11f, 0.15f, p) * (1.0f - Smooth(0.17f, 0.22f, p)) : 0.0f;

        // The magazine falls out (speeding up like gravity), then slides back in (slowing down)
        float magDrop = 0.0f;
        if (reloading)
        {
            float fall = glm::clamp((p - 0.15f) / 0.15f, 0.0f, 1.0f);
            float rise = glm::clamp((p - 0.55f) / 0.17f, 0.0f, 1.0f);
            magDrop = fall * fall * std::pow(1.0f - rise, 3.0f);
        }

        // The slide: kicks back with each shot, locks back when the gun is empty,
        // and gets racked by the left hand at the end of a reload
        float kick = glm::clamp(recoil * 1.8f, 0.0f, 1.0f);
        float locked = 0.0f;
        if (gun.Ammo() == 0)
        {
            locked = reloading ? 1.0f - Smooth(0.895f, 0.92f, p) : 1.0f;
        }
        float rack = reloading ? Smooth(0.85f, 0.875f, p) * (1.0f - Smooth(0.895f, 0.92f, p)) : 0.0f;
        float slide = std::max({ kick, locked, rack });

        // Where the left hand is (relative to where it rests under the grip)
        glm::vec3 leftOffset(0.0f);
        if (reloading)
        {
            leftOffset = Sample(LeftHandReloadKeys(), p);
        }
        bool spareMagazine = reloading && p > 0.40f && p < 0.62f;

        glm::mat4 base = BaseMatrix(view, gun, bob, tilt, slap);

        if (m_Gun)
        {
            std::vector<NodeTransform> animated;
            animated.push_back({ slideNode, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, slide * slideTravel)) });
            animated.push_back({ magazineNode, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -magDrop * magazineFall, 0.0f)) });
            m_Gun->Draw(shader, base * FitMatrix(), animated);
        }
        else
        {
            DrawPlaceholderGun(shader, cube, base, magDrop);
        }

        DrawHands(shader, cube, base, leftOffset, thumbPress, recoil * 5.0f, spareMagazine);
        shader.SetFloat("fill", 0.0f);
    }

private:
    struct Key
    {
        float t;
        glm::vec3 v;
    };

    // 0 before a, 1 after b, smooth in between
    static float Smooth(float a, float b, float x)
    {
        float t = glm::clamp((x - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    // Glides smoothly through a list of keyframes (time, position) without stopping at each one
    static glm::vec3 Sample(const std::vector<Key>& keys, float t)
    {
        if (t <= keys.front().t) return keys.front().v;
        if (t >= keys.back().t) return keys.back().v;

        size_t i = 1;
        while (keys[i].t < t) ++i;                      // t sits between keys[i - 1] and keys[i]
        const Key& a = keys[i - 1];
        const Key& b = keys[i];

        float dt = b.t - a.t;
        float s = (t - a.t) / dt;

        // The speed the hand has at each end of this stretch (zero at the very first and last key)
        glm::vec3 slopeA = (i >= 2) ? (b.v - keys[i - 2].v) / (b.t - keys[i - 2].t) : glm::vec3(0.0f);
        glm::vec3 slopeB = (i + 1 < keys.size()) ? (keys[i + 1].v - a.v) / (keys[i + 1].t - a.t) : glm::vec3(0.0f);

        float s2 = s * s;
        float s3 = s2 * s;
        return (2.0f * s3 - 3.0f * s2 + 1.0f) * a.v + (s3 - 2.0f * s2 + s) * dt * slopeA
             + (-2.0f * s3 + 3.0f * s2) * b.v + (s3 - s2) * dt * slopeB;
    }

    // The left hand's path during a reload, as offsets from its resting spot under the grip.
    // Time is 0..1 through the reload. Units are world units: x right, y up, z toward you.
    static const std::vector<Key>& LeftHandReloadKeys()
    {
        static const std::vector<Key> keys = {
            { 0.00f, {  0.000f,  0.000f,  0.000f } },   // holding the grip
            { 0.08f, { -0.015f, -0.020f,  0.015f } },   // eases away
            { 0.18f, { -0.030f, -0.060f,  0.030f } },   // under the magazine
            { 0.30f, { -0.060f, -0.280f,  0.100f } },   // pulls the old magazine out
            { 0.40f, { -0.100f, -0.550f,  0.200f } },   // down at the belt (off screen)
            { 0.50f, { -0.080f, -0.380f,  0.140f } },   // coming back up with a new magazine
            { 0.60f, { -0.020f, -0.090f,  0.040f } },   // under the grip again
            { 0.68f, {  0.000f, -0.045f,  0.010f } },   // pushing the magazine in
            { 0.74f, {  0.000f, -0.030f,  0.010f } },   // slap!
            { 0.78f, { -0.010f, -0.060f,  0.000f } },   // lets go
            { 0.85f, { -0.030f,  0.198f, -0.005f } },   // grabs the slide
            { 0.875f,{ -0.030f,  0.198f,  0.035f } },   // pulls it back
            { 0.90f, { -0.030f,  0.198f, -0.005f } },   // lets it fly forward
            { 0.95f, { -0.012f,  0.050f, -0.002f } },   // returns
            { 1.00f, {  0.000f,  0.000f,  0.000f } },   // holding the grip again
        };
        return keys;
    }

    // Where the gun is held: stuck to the camera, lower right, kicked by recoil, swaying with the mouse.
    // In camera space, +X is right, +Y is up, and the camera looks down -Z.
    glm::mat4 BaseMatrix(const glm::mat4& view, const Gun& gun, const glm::vec3& bob,
                         float tilt, float slap) const
    {
        const glm::vec3 rest(0.20f, -0.18f, -0.60f);   // right, down, forward. Tweak these to move everything.

        float lowered = 1.0f - gun.Raised();           // 1 when the gun is put away
        float recoil = gun.Recoil();

        glm::vec3 offset = rest + bob;
        offset.x += m_Sway.x - 0.05f * tilt;
        offset.y += m_Sway.y + 0.03f * tilt - 0.012f * slap - 0.50f * lowered + 0.010f * recoil;
        offset.z += 0.03f * tilt + 0.07f * recoil;

        glm::mat4 matrix = glm::inverse(view);         // camera space -> world space
        matrix = glm::translate(matrix, offset);
        matrix = glm::rotate(matrix, glm::radians(2.0f) + m_Sway.x * 1.2f, glm::vec3(0.0f, 1.0f, 0.0f));
        matrix = glm::rotate(matrix, glm::radians(5.0f * recoil - 40.0f * lowered + 8.0f * tilt) + m_Sway.y * 1.2f,
                             glm::vec3(1.0f, 0.0f, 0.0f));
        matrix = glm::rotate(matrix, glm::radians(-18.0f * tilt), glm::vec3(0.0f, 0.0f, 1.0f));   // cants the gun
        return matrix;
    }

    // Centres the model on itself, scales it to gunLength, and spins it
    glm::mat4 FitMatrix() const
    {
        glm::vec3 size = m_Max - m_Min;
        float longest = std::max({ size.x, size.y, size.z, 0.0001f });
        float scale = gunLength / longest;
        glm::vec3 center = (m_Min + m_Max) * 0.5f;

        glm::mat4 fit = glm::rotate(glm::mat4(1.0f), glm::radians(gunYawDegrees), glm::vec3(0.0f, 1.0f, 0.0f));
        fit = glm::scale(fit, glm::vec3(scale));
        return glm::translate(fit, -center);
    }

    void DrawBox(const Shader& shader, const Mesh& cube, const glm::mat4& parent,
                 const glm::vec3& center, const glm::vec3& size, const glm::vec3& color) const
    {
        Material material;
        material.color = color;
        material.specStrength = 0.0f;
        material.shininess = 8.0f;
        material.Apply(shader);

        shader.SetMat4("model", glm::scale(glm::translate(parent, center), size));
        cube.Draw();
    }

    // An arm that starts at the wrist and runs back toward the camera (+Z),
    // angled down (pitch) and sideways (yaw): bare forearm first, then the sleeve
    void DrawArm(const Shader& shader, const Mesh& cube, const glm::mat4& parent,
                 const glm::vec3& wrist, float yawDegrees, float pitchDegrees) const
    {
        glm::mat4 arm = glm::translate(parent, wrist);
        arm = glm::rotate(arm, glm::radians(yawDegrees), glm::vec3(0.0f, 1.0f, 0.0f));
        arm = glm::rotate(arm, glm::radians(pitchDegrees), glm::vec3(1.0f, 0.0f, 0.0f));

        DrawBox(shader, cube, arm, glm::vec3(0.0f, 0.0f, 0.09f), glm::vec3(0.066f, 0.066f, 0.18f), skinColor);
        DrawBox(shader, cube, arm, glm::vec3(0.0f, 0.0f, 0.48f), glm::vec3(0.078f, 0.078f, 0.60f), sleeveColor);
    }

    // Positions are in the gun's held space: the gun is centred there, its muzzle points
    // down -Z, so the grip is toward the back (+Z) and the bottom (-Y).
    // These numbers fit the USP pistol. Nudge them if the hands look off.
    void DrawHands(const Shader& shader, const Mesh& cube, const glm::mat4& base,
                   const glm::vec3& leftOffset, float thumbPress, float armKick, bool spareMagazine) const
    {
        // Right hand: a fist around the grip, with a thumb along the side that presses the mag release
        DrawBox(shader, cube, base, glm::vec3(0.006f, -0.062f, 0.142f), glm::vec3(0.082f, 0.105f, 0.115f), skinColor);
        DrawBox(shader, cube, base, glm::vec3(-0.034f, -0.008f - 0.008f * thumbPress, 0.120f + 0.004f * thumbPress),
                glm::vec3(0.030f, 0.030f, 0.075f), skinColor);
        DrawArm(shader, cube, base, glm::vec3(0.010f, -0.070f, 0.200f), 8.0f, 22.0f + armKick);

        // Left hand: supports the grip from below, and does the reloading
        glm::mat4 left = glm::translate(base, leftOffset);
        DrawBox(shader, cube, left, glm::vec3(-0.020f, -0.118f, 0.105f), glm::vec3(0.070f, 0.068f, 0.092f), skinColor);
        DrawArm(shader, cube, left, glm::vec3(-0.030f, -0.125f, 0.150f), -14.0f, 24.0f + armKick);

        // The fresh magazine, held in the left hand on its way up from the belt
        if (spareMagazine)
        {
            DrawBox(shader, cube, left, glm::vec3(-0.020f, -0.043f, 0.105f), glm::vec3(0.032f, 0.095f, 0.050f),
                    glm::vec3(0.10f, 0.10f, 0.12f));
        }
    }

    // Used when there's no gun.glb: a body, a barrel and a grip made of boxes
    void DrawPlaceholderGun(const Shader& shader, const Mesh& cube, const glm::mat4& base, float magDrop) const
    {
        const glm::vec3 dark(0.12f, 0.12f, 0.14f);
        DrawBox(shader, cube, base, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.07f, 0.12f, 0.40f), dark);
        DrawBox(shader, cube, base, glm::vec3(0.0f, 0.035f, -0.32f), glm::vec3(0.035f, 0.035f, 0.30f), dark);
        DrawBox(shader, cube, base, glm::vec3(0.0f, -0.11f - 0.39f * magDrop, 0.14f), glm::vec3(0.05f, 0.12f, 0.06f), dark);
    }

    std::unique_ptr<Model> m_Gun;
    glm::vec3 m_Min{0.0f};
    glm::vec3 m_Max{0.0f};
    glm::vec2 m_Sway{0.0f};
};