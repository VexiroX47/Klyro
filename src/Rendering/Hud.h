#pragma once

#include <glad/glad.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "Shader.h"

class Hud
{
public:
    explicit Hud(const std::string& assetDir)
        : m_Shader(assetDir + "/Shaders/hud.vert", assetDir + "/Shaders/hud.frag")
    {
        // A unit square (0..1), stretched and moved by the shader for every rectangle
        const float quad[] = { 0.0f, 0.0f,  1.0f, 0.0f,  0.0f, 1.0f,  1.0f, 1.0f };

        glGenVertexArrays(1, &m_VAO);
        glGenBuffers(1, &m_VBO);
        glBindVertexArray(m_VAO);
        glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
        glBindVertexArray(0);
    }

    ~Hud()
    {
        glDeleteVertexArrays(1, &m_VAO);
        glDeleteBuffers(1, &m_VBO);
    }

    Hud(const Hud&) = delete;
    Hud& operator=(const Hud&) = delete;

    bool IsValid() const { return m_Shader.IsValid(); }

    // Start drawing 2D things on top of the screen
    void Begin(int width, int height)
    {
        m_Width = width;
        m_Height = height;

        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        m_Shader.Bind();
        m_Shader.SetVec3("screenSize", glm::vec3(static_cast<float>(width), static_cast<float>(height), 0.0f));
        glBindVertexArray(m_VAO);
    }

    void End()
    {
        glBindVertexArray(0);
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
    }

    // A filled rectangle, in pixels. (0, 0) is the top-left corner of the screen.
    void Rect(float x, float y, float w, float h, const glm::vec3& color, float alpha = 1.0f) const
    {
        m_Shader.SetVec3("rectPos", glm::vec3(x, y, 0.0f));
        m_Shader.SetVec3("rectSize", glm::vec3(w, h, 0.0f));
        m_Shader.SetVec3("color", color);
        m_Shader.SetFloat("alpha", alpha);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // extraGap: pixels the crosshair spreads apart (used for recoil). hit: turns it red.
    void DrawCrosshair(float extraGap, bool hit) const
    {
        const float scale = static_cast<float>(m_Height) / 720.0f;   // keeps the size right on any screen
        const float cx = std::floor(m_Width * 0.5f);
        const float cy = std::floor(m_Height * 0.5f);

        const float thickness = std::max(2.0f, std::round(3.0f * scale));
        const float length = std::max(4.0f, std::round(9.0f * scale));
        const float gap = std::round((4.0f + extraGap) * scale);
        const float outline = std::max(1.0f, std::round(scale));
        const float half = thickness * 0.5f;

        const glm::vec3 color = hit ? glm::vec3(1.0f, 0.25f, 0.25f) : glm::vec3(0.35f, 1.0f, 0.45f);
        const glm::vec3 black(0.0f);

        // x, y, width, height of the four bars: top, bottom, left, right
        const float bars[4][4] = {
            { cx - half,          cy - gap - length, thickness, length },
            { cx - half,          cy + gap,          thickness, length },
            { cx - gap - length,  cy - half,         length,    thickness },
            { cx + gap,           cy - half,         length,    thickness },
        };

        // Outlines first, so one bar's outline never covers another bar
        for (const auto& b : bars)
        {
            Rect(b[0] - outline, b[1] - outline, b[2] + 2.0f * outline, b[3] + 2.0f * outline, black, 0.85f);
        }
        for (const auto& b : bars)
        {
            Rect(b[0], b[1], b[2], b[3], color);
        }
    }

        // One digit drawn from seven bars, like a digital clock. x, y = top-left corner, h = digit height.
    void DrawDigit(int digit, float x, float y, float h, const glm::vec3& color, float alpha = 1.0f) const
    {
        static const bool lit[10][7] = {
            {1, 1, 1, 0, 1, 1, 1},  
            {0, 0, 1, 0, 0, 1, 0}, 
            {1, 0, 1, 1, 1, 0, 1},  
            {1, 0, 1, 1, 0, 1, 1},   
            {0, 1, 1, 1, 0, 1, 0},   
            {1, 1, 0, 1, 0, 1, 1},  
            {1, 1, 0, 1, 1, 1, 1},  
            {1, 0, 1, 0, 0, 1, 0},   
            {1, 1, 1, 1, 1, 1, 1}, 
            {1, 1, 1, 1, 0, 1, 1}, 
        };
        if (digit < 0 || digit > 9)
        {
            return;
        }

        const float w = h * 0.55f;       // digit width
        const float t = h * 0.14f;       // bar thickness
        const float half = h * 0.5f;

        const float bars[7][4] = {
            { x + t,     y,                   w - 2.0f * t, t },                // top
            { x,         y + t,               t, half - 1.5f * t },             // top-left
            { x + w - t, y + t,               t, half - 1.5f * t },             // top-right
            { x + t,     y + half - 0.5f * t, w - 2.0f * t, t },                // middle
            { x,         y + half + 0.5f * t, t, half - 1.5f * t },             // bottom-left
            { x + w - t, y + half + 0.5f * t, t, half - 1.5f * t },             // bottom-right
            { x + t,     y + h - t,           w - 2.0f * t, t },                // bottom
        };

        for (int i = 0; i < 7; ++i)
        {
            if (lit[digit][i])
            {
                Rect(bars[i][0], bars[i][1], bars[i][2], bars[i][3], color, alpha);
            }
        }
    }

    // A whole number, lined up against rightX. Returns the x where it starts on the left.
    float DrawNumber(int value, float rightX, float y, float h, const glm::vec3& color, float alpha = 1.0f) const
    {
        const std::string text = std::to_string(std::max(value, 0));
        const float w = h * 0.55f;
        const float gap = h * 0.22f;
        const float count = static_cast<float>(text.size());
        const float total = count * w + (count - 1.0f) * gap;
        const float shadow = std::max(1.0f, h * 0.06f);

        float x = rightX - total;
        for (char c : text)
        {
            DrawDigit(c - '0', x + shadow, y + shadow, h, glm::vec3(0.0f), alpha * 0.55f);   // drop shadow
            DrawDigit(c - '0', x, y, h, color, alpha);
            x += w + gap;
        }
        return rightX - total;
    }

private:
    Shader m_Shader;
    unsigned int m_VAO = 0;
    unsigned int m_VBO = 0;
    int m_Width = 1;
    int m_Height = 1;
};