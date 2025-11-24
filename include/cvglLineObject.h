#pragma once
#include "cvglObjectBase.h"
#include <glm/glm.hpp>

struct LineVertex {
    glm::vec2 prev_pos;
    glm::vec2 current_pos;
    glm::vec2 next_pos;
    float side;
};

class cvglLineObject : public cvglObjectBase
{
public:
    void upload() override;
    void clear() override;

    void addVertices(const std::vector<LineVertex>& vertices);

private:
    std::vector<LineVertex> m_vertices;
    bool m_is_dirty = true;
};
