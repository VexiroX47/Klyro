#pragma once

#include <glm/glm.hpp>

struct GLFWwindow;
GLFWwindow* GetHandle() const { return m_Handle; }

class Window
{
public:
    Window(int width, int height, const char* title);
    ~Window();

    bool IsValid() const;
    bool ShouldClose() const;
    void Close();
    void SwapBuffers();
    void PollEvents();

    bool IsKeyDown(int key) const;
    bool IsMouseButtonDown(int button) const;
    glm::vec2 GetMouseDelta();
    void SetCursorCaptured(bool captured);

    int GetWidth() const;
    int GetHeight() const;
    float GetAspect() const;

private:
    GLFWwindow* m_Handle = nullptr;
    double m_LastMouseX = 0.0;
    double m_LastMouseY = 0.0;
    bool m_FirstMouse = true;
};
