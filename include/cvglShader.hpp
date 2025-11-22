#pragma once

// Include standard headers
#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_map>

#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>

#define GLM_ENABLE_EXPERIMENTAL 1
#include <glm/gtx/transform.hpp> // after <glm/glm.hpp>

//#include "opencv2/core/utility.hpp"

class cvglShader
{
public:
    cvglShader(){}
    cvglShader(GLuint id) : m_shaderProgram(id), freeShader(false) {}
    cvglShader(const char * vertex_file_path, const char * fragment_file_path)
    {
        loadShaderFiles(vertex_file_path, fragment_file_path);
    }
    cvglShader(const std::string& vertex_file_path, const std::string& fragment_file_path)
    {
        loadShaderFiles(vertex_file_path, fragment_file_path);
    }
    cvglShader(const std::string& vertex_file_path, const std::string& fragment_file_path, const std::string& geometry_file_path);

    ~cvglShader()
    {
        if( m_shaderProgram && freeShader )
            glDeleteProgram(m_shaderProgram);
    }


    int loadShaderFiles(const char * vertex_file_path, const char * fragment_file_path);
    int loadShaderFiles(const std::string& vertex_file_path, const std::string& fragment_file_path);
    int loadShaderFiles(const std::string& vertex_file_path, const std::string& fragment_file_path, const std::string& geometry_file_path);

    int loadShaders(const char *vertex_src, const char *fragment_src);

    int loadShaders(const char * vertex_src, const char * fragment_src, const char* geometry_src);

    inline GLuint use()
    {
        glUseProgram(m_shaderProgram);
/*
        for( auto& u : uniforms )
        {
            printf("%u %s %u %u\n", m_shaderProgram, u.first.c_str(), u.second, glGetUniformLocation(m_shaderProgram,  u.first.c_str()) );
        }
*/
        return m_shaderProgram;
    }


    void setBool(const std::string &name, bool value)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform1i(it->second, (int)value);
    }

    void setInt(const std::string &name, int value)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform1i(it->second, value);
    }

    void setFloat(const std::string &name, float value)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform1f(it->second, value);
    }

    void setVec2(const std::string &name, const glm::vec2 &value)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform2fv(it->second, 1, &value[0]);
    }

    void setVec2(const std::string &name, float x, float y)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform2f(it->second, x, y);
    }


    void setVec3(const std::string &name, const glm::vec3 &value)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform3fv(it->second, 1, &value[0]);
    }

    void setVec3(const std::string &name, float x, float y, float z)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform3f(it->second, x, y,z);
    }

    void setVec4(const std::string &name, const glm::vec4 &value)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform4fv(it->second, 1, &value[0]);
    }

    void setVec4(const std::string &name, float x, float y, float z, float w)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniform4f(it->second, x, y, z, w);
    }

    void setMat2(const std::string &name, const glm::mat2 &mat)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniformMatrix2fv(it->second, 1, GL_FALSE, &mat[0][0]);
    }

    void setMat3(const std::string &name, const glm::mat3 &mat)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniformMatrix3fv(it->second, 1, GL_FALSE, &mat[0][0]);
    }

    void setMat4(const std::string &name, const glm::mat4 &mat)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) glUniformMatrix4fv(it->second, 1, GL_FALSE, &mat[0][0]);
    }


    inline GLuint getID(){ return m_shaderProgram; }

    inline GLuint getShaderAttrLocation(const char *name)
    {
        return glGetUniformLocation(m_shaderProgram, name );
    }

    inline GLuint getUniformLocation(const std::string& name)
    {
        auto it = uniforms.find(name);
        if (it != uniforms.end()) {
            return it->second;
        }
        // Return an invalid location if not found
        return -1;
    }

private:


    static GLuint compileShader(GLenum type, const char* source, const char* type_str);


    GLuint m_shaderProgram = 0;

    bool freeShader = true;

    const GLsizei maxNameLength = 28;
    std::unordered_map<std::string, GLuint> uniforms;

    std::string getFileString(const char * file_path)
    {
        std::ifstream in(file_path);
        if (!in.is_open()) {
            std::cerr << "ERROR::SHADER::FILE_NOT_FOUND: " << file_path << std::endl;
            return "";
        }
        std::stringstream sstr;
        sstr << in.rdbuf();
        return sstr.str();
    }

};
