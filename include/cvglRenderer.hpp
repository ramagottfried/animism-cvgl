#pragma once

#include "cvglShader.hpp"
#include "Drawable.hpp"
#include <glm/glm.hpp>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>

class cvglRenderer {
public:
    bool init();

    // The primary draw call, now accepting a list of objects to render.
    void draw(const std::vector<const Drawable*>& sorted_drawables,
        const std::unordered_map<std::string,
        std::unique_ptr<ShaderSpec>>& specs,
        const glm::mat4& transform,
        const RenderContext& context);

    // --- Shader Management ---
    void registerShader(const std::string& name, std::unique_ptr<cvglShader> shader);
    cvglShader* getShader(const std::string& name);

private:
    std::unordered_map<std::string, std::unique_ptr<cvglShader>> m_shaders;
};
