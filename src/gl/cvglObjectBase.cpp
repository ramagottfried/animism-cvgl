//
// Created by Gottfried Rama on 23.11.2025.
//

#include "cvglObjectBase.h"


// The base class constructor/destructor just manage the OpenGL handles.
cvglObjectBase::cvglObjectBase()
{
    glGenVertexArrays(1, &m_VAO);
    glGenBuffers(1, &m_VBO);
    glGenBuffers(1, &m_EBO);
}

cvglObjectBase::~cvglObjectBase()
{
    glDeleteVertexArrays(1, &m_VAO);
    glDeleteBuffers(1, &m_VBO);
    glDeleteBuffers(1, &m_EBO);
}

// The draw call is generic and can live in the base class.
void cvglObjectBase::draw(GLenum mode)
{
    // If there's nothing to draw, exit early.
    if (m_vertex_count == 0) return;

    glBindVertexArray(m_VAO);

    if (m_index_count > 0) {
        // Draw using the element buffer if we have indices
//        std::cout << "    -> Drawing VIA INDICES: glDrawElements(mode=" << mode << ", count=" << m_index_count << ")\n";
        glDrawElements(mode, m_index_count, GL_UNSIGNED_INT, 0);
    } else {
        // Otherwise, draw the vertices directly
//        std::cout << "    -> Drawing VIA VERTICES: glDrawArrays(mode=" << mode << ", count=" << m_vertex_count << ")\n";
        glDrawArrays(mode, 0, m_vertex_count);
    }

    glBindVertexArray(0);
}

