#include "cvglLineObject.h"

void cvglLineObject::clear()
{
    m_vertices.clear();
    m_vertex_count = 0;
    m_is_dirty = true;
}

void cvglLineObject::addVertices(const std::vector<LineVertex>& vertices)
{
    if (vertices.empty()) return;

    // --- DEGENERATE TRIANGLE FIX ---
    // If the buffer already contains vertices from a previous shape,
    // we must insert a break in the triangle strip.
    if (!m_vertices.empty())
    {
        // 1. Add the last vertex of the PREVIOUS strip again.
        m_vertices.push_back(m_vertices.back());
        // 2. Add the first vertex of the NEW strip.
        m_vertices.push_back(vertices.front());
    }

    // Append the new vertices to the internal buffer.
    m_vertices.insert(m_vertices.end(), vertices.begin(), vertices.end());
    m_is_dirty = true;
}

void cvglLineObject::upload()
{
    if (!m_is_dirty || m_vertices.empty()) return;

    m_vertex_count = m_vertices.size();

    glBindVertexArray(m_VAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
    glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(LineVertex), m_vertices.data(), GL_DYNAMIC_DRAW);

    // Describe the vertex layout for the line extrusion shader
    glEnableVertexAttribArray(0); // prev_pos
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, prev_pos));

    glEnableVertexAttribArray(1); // current_pos
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, current_pos));

    glEnableVertexAttribArray(2); // next_pos
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, next_pos));

    glEnableVertexAttribArray(3); // side
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, side));

    // Explicitly unbind any Element Buffer Object from this VAO's state.
    // This object uses glDrawArrays and must not have an EBO bound.
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    glBindVertexArray(0);
    m_is_dirty = false;
}
