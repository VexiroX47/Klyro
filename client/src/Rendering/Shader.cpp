#include "Shader.h"

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <fstream>
#include <iostream>
#include <sstream>

static std::string ReadFile(const std::string& path)
{
    std::ifstream file(path);
    if (!file)
    {
        std::cerr << "Could not open shader file: " << path << "\n";
        return "";
    }
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

static unsigned int Compile(unsigned int type, const std::string& source, const std::string& name)
{
    unsigned int id = glCreateShader(type);
    const char* src = source.c_str();
    glShaderSource(id, 1, &src, nullptr);
    glCompileShader(id);

    int ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[2048];
        glGetShaderInfoLog(id, sizeof(log), nullptr, log);
        std::cerr << "Shader compile error in " << name << ":\n" << log << "\n";
        glDeleteShader(id);
        return 0;
    }
    return id;
}

Shader::Shader(const std::string& vertexPath, const std::string& fragmentPath)
{
    std::string vertSource = ReadFile(vertexPath);
    std::string fragSource = ReadFile(fragmentPath);
    if (vertSource.empty() || fragSource.empty())
    {
        return;
    }

    unsigned int vert = Compile(GL_VERTEX_SHADER, vertSource, vertexPath);
    unsigned int frag = Compile(GL_FRAGMENT_SHADER, fragSource, fragmentPath);
    if (!vert || !frag)
    {
        if (vert) glDeleteShader(vert);
        if (frag) glDeleteShader(frag);
        return;
    }

    m_Program = glCreateProgram();
    glAttachShader(m_Program, vert);
    glAttachShader(m_Program, frag);
    glLinkProgram(m_Program);

    int ok = 0;
    glGetProgramiv(m_Program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[2048];
        glGetProgramInfoLog(m_Program, sizeof(log), nullptr, log);
        std::cerr << "Shader link error:\n" << log << "\n";
        glDeleteProgram(m_Program);
        m_Program = 0;
    }

    glDeleteShader(vert);
    glDeleteShader(frag);
}

Shader::~Shader()
{
    if (m_Program) glDeleteProgram(m_Program);
}

void Shader::Bind() const { glUseProgram(m_Program); }

int Shader::Location(const char* name) const
{
    return glGetUniformLocation(m_Program, name);
}

void Shader::SetInt(const char* name, int value) const { glUniform1i(Location(name), value); }
void Shader::SetFloat(const char* name, float value) const { glUniform1f(Location(name), value); }
void Shader::SetVec3(const char* name, const glm::vec3& value) const { glUniform3fv(Location(name), 1, glm::value_ptr(value)); }
void Shader::SetMat4(const char* name, const glm::mat4& value) const { glUniformMatrix4fv(Location(name), 1, GL_FALSE, glm::value_ptr(value)); }