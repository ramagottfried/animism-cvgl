
#include "gl/Mesh.hpp"


// The base class constructor/destructor just manage the OpenGL handles.
Mesh::Mesh()
{
    glGenVertexArrays(1, &m_VAO);
    glGenBuffers(1, &m_VBO);
    glGenBuffers(1, &m_EBO);
}

Mesh::~Mesh()
{
    glDeleteVertexArrays(1, &m_VAO);
    glDeleteBuffers(1, &m_VBO);
    glDeleteBuffers(1, &m_EBO);
}

void Mesh::draw(GLenum mode)
{
    // If there's nothing to draw, exit early.
    if (m_vertex_count == 0) return;

    glBindVertexArray(m_VAO);

    if (m_index_count > 0) {
        // Draw using the element buffer if we have indices
        glDrawElements(mode, m_index_count, GL_UNSIGNED_INT, 0);
    } else {
        // Otherwise, draw the vertices directly
        glDrawArrays(mode, 0, m_vertex_count);
    }

    glBindVertexArray(0);
}

