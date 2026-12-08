#include "cvglRenderer.hpp"
 #include "StandardShaderSpecs.hpp"

 bool cvglRenderer::init()
 {
     // This method is now much simpler as shader loading is handled by the Scene.
     // It could be used for other renderer-specific setup in the future.
     return true;
 }

 void cvglRenderer::draw(const std::vector<const Drawable*>& sorted_drawables, const std::unordered_map<std::string, std::unique_ptr<ShaderSpec>>& specs, const RenderContext& context)
 {
     for (const auto* d : sorted_drawables)
     {
        if (d->camera_space && !context.cameraToScreen) continue;
        if (!d->enabled || !d->mesh || d->mesh->getVertexCount() == 0) {
            //std::cout << "bailing on " << d->name << " enabled " << d->enabled << " mesh " << d->mesh << " count " << d->mesh->getVertexCount() << std::endl;
            continue;
        }
        cvglShader* current_shader = getShader(d->shader_name);
        if (!current_shader) continue;

        if (!specs.count(d->shader_name)) continue;
        const auto& spec = specs.at(d->shader_name);

        // 1. Activate the shader program for this object.
        current_shader->use();

        // 2. Set common uniforms that apply to all objects.
        current_shader->setMat4(common_uniform::TransformMatrix,
                                d->camera_space ? context.cameraToScreen->ndcMatrix() : glm::mat4(1.0f));
        if (d->camera_space)
        {
            glEnable(GL_SCISSOR_TEST);
            glScissor(context.cameraScissor.x, context.cameraScissor.y, context.cameraScissor.z, context.cameraScissor.w);
        }
        else
            glDisable(GL_SCISSOR_TEST);

        // 3. Delegate to the ShaderSpec to set its specific uniforms.
        spec->setupUniforms(current_shader, d->attributes.get(), context);

        // Bind texture if it exists (common to multiple shaders)
        if(d->external_texture)
        {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, d->external_texture);
        }
        else if(d->texture) d->texture->bind();

         // 4. Draw the mesh
         d->mesh->draw(d->draw_mode);
     }
     glDisable(GL_SCISSOR_TEST);
 }

 void cvglRenderer::registerShader(const std::string& name, std::unique_ptr<cvglShader> shader)
 {
     if (shader) {
         m_shaders[name] = std::move(shader);
     }
 }

 cvglShader* cvglRenderer::getShader(const std::string& name)
 {
     if (m_shaders.count(name)) {
         return m_shaders.at(name).get();
     }
     return nullptr;
 }