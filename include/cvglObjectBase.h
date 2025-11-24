#pragma once
#include <iostream>
#include <vector>
#include <glad/glad.h>

class cvglObjectBase
{
public:
    cvglObjectBase();
    virtual ~cvglObjectBase(); // CRITICAL: Destructor must be virtual for polymorphism.

    virtual void upload() = 0;
    virtual void clear() = 0;

    // --- Common GPU Interaction ---
    void draw(GLenum mode);
    size_t getVertexCount() const { return m_vertex_count; }
    size_t getIndexCount() const { return m_index_count; }

protected:
    // Common OpenGL handles shared by all subclasses
    GLuint m_VAO = 0;
    GLuint m_VBO = 0;
    GLuint m_EBO = 0;

    // Counts are managed by subclasses but used by the base draw() call
    size_t m_vertex_count = 0;
    size_t m_index_count = 0;


};
