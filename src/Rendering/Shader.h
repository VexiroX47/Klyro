#pragma once

#include <string>
#include <glm/glm.hpp>

class Shader
{
public:
    Shader(const std::string& vertexPath, const std::string& fragmentPath);
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

     bool IsValid() const { return m_Program != 0; }
    void Bind() const;

    void SetInt(const char* name, int value) const;
    void SetFloat(const char* name, float value) const;
    void SetVec3(const char* name, const glm::vec3& value) const;
    void SetMat4(const char* name, const glm::mat4& value) const;

private:
    int Location(const char* name) const;
    unsigned int m_Program = 0;
};