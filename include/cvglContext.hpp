#pragma once

// Include standard headers
#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>


#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>

#define GLM_ENABLE_EXPERIMENTAL 1
#include <glm/gtx/transform.hpp> // after <glm/glm.hpp>

//#include "opencv2/core/utility.hpp"

struct RenderContext {
    float aspectRatio;
    int windowHeight;
};

class cvglContext
{
public:
    cvglContext();
    ~cvglContext();
    void resize_callback(int w, int h);

    void setupWindow(int width, int height, std::string name = "cvgl" );
    void flip( bool x, bool y);

    void set_time_uniform(float t);
    /*
    int loadShaderFiles(const char * vertex_file_path, const char * fragment_file_path);
    int loadShaderFiles(const std::string& vertex_file_path, const std::string& fragment_file_path);

    int loadShaders(const GLchar* vertex_src, const GLchar* fragment_src);

    inline GLuint getShader(){ return m_shaderProgram; }

    inline GLuint getShaderAttrLocation(const char *name)
    {
        return glGetUniformLocation(m_shaderProgram, name );
    }

    */
  //  void genTexture();
    //void setMatTexture(cv::Mat mat);
    

    inline bool isActive()
    {
        return (glfwGetCurrentContext() != NULL);
    }
    
    
    inline void clearColor(float r, float b, float g, float a)
    {
        glClearColor(r, g, b, a);
    }

    /*
    inline void resetTransform()
    {
        glUniformMatrix4fv(m_transformAttrib, 1, GL_FALSE, &m_transform_matrix[0][0]);
        m_update_transform_matrix = false;
    }
    */

    inline glm::mat4 getTransform()
    {
        return m_transform_matrix;
    }

    inline float getScaleX()
    {
        return m_x_scale;
    }

    inline float getScaleY()
    {
        return m_y_scale;
    }

    inline void clear()
    {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
        if( m_update_transform_matrix ){
          //  resetTransform();
        }
    }
    
    inline void updateViewport(bool force = false)
    {
        if ( m_update_viewport || force )
        {
            int _vpSize[2] = {0,0};
            glfwGetFramebufferSize( m_window, &_vpSize[0], &_vpSize[1] );
            glViewport( 0, 0, _vpSize[0], _vpSize[1] );
            m_update_viewport = false;
        }
    }

    inline void drawAndPoll()
    {
        glfwSwapBuffers(m_window);
        glfwPollEvents();
    }
    
    // the glfw loop can only be on the main thread!
    inline void doPollLoop()
    {
        while(!m_should_close)
        {
            glfwPollEvents();
            m_should_close = shouldClose();
        }
    }
    
    inline int shouldClose()
    {
        return (glfwGetKey(m_window, GLFW_KEY_ESCAPE ) == GLFW_PRESS) || glfwWindowShouldClose(m_window)  ;
    }
    
    void useShader()
    {
        glUseProgram(m_shaderProgram);
    }
    
    
    void printFPS()
    {
        time = glfwGetTime();
        std::cout << 1.0f / (time - prevtime) << std::endl;
        prevtime = time;
    }
    
    void runningAvgFPS()
    {
        time = glfwGetTime();
        double fps = 1.0f / (time - prevtime);
        accumulator = (accumulator_alpha * fps) + (1.0 - accumulator_alpha) * accumulator;
        std::cout << accumulator << std::endl;
        prevtime = time;
    }
    
    inline bool isClosing() { return m_should_close; }

    inline double getAspectRatio(){ return m_aspectRatio; }

    RenderContext getRenderContext() const;

    void bindDefaultFramebuffer()
    {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);

        glEnable(GL_BLEND);
        // --- FIX: Use standard alpha blending to match the rest of the app ---
        // This was previously set to (GL_ONE, GL_ONE_MINUS_SRC_ALPHA), which is for pre-multiplied alpha.
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);


    }

    void bindTextureByID(GLuint tex_id)
    {
        glBindTexture(GL_TEXTURE_2D, tex_id);
    }

    inline GLFWwindow* getWindow(){ return m_window; }

    void enterFullScreen()
    {
        GLFWmonitor* current_monitor = glfwGetWindowMonitor(m_window);
        
        // null if not currently full screen
        if(current_monitor == NULL)
        {
            initMonitors();
            glfwGetWindowPos(m_window, &win_xpos, &win_ypos);
            // log position for exiting, size is already cached
        }
        else
        {
            for( int i = 0; i < monitors.size(); i++ )
            {
                if( current_monitor == monitors[i] ){
                    current_monitor_index = i;
                    break;
                }
            }
        }
        
        current_monitor_index = (current_monitor_index + 1) % monitors.size();
        
        const GLFWvidmode* mode = glfwGetVideoMode( monitors[current_monitor_index] );
         
        glfwSetWindowMonitor(m_window, monitors[current_monitor_index], 0, 0, mode->width, mode->height, mode->refreshRate);
    }
    
    void exitFullScreen()
    {
        // if currently full screen
        if( glfwGetWindowMonitor(m_window) != NULL )
        {
            glfwSetWindowMonitor(m_window, NULL, win_xpos, win_ypos, m_wind_w, m_wind_h, 0);
            current_monitor_index = -1;
        }
    }
    
    void initMonitors(){
        int count = 0;
        GLFWmonitor **monitorPtrs = glfwGetMonitors(&count);
        for(int i = 0; i < count; i++)
            monitors.emplace_back(monitorPtrs[i]);
    }

    inline size_t getWindowHeight() const { return m_wind_h; }

private:
    
    GLFWwindow* m_window = nullptr;
    
    std::vector<GLFWmonitor*> monitors;
    int current_monitor_index = -1;
    
    GLuint m_shaderProgram = 0;
    GLuint m_vertexShader = 0;
    GLuint m_fragmentShader = 0;
    
    size_t m_wind_h, m_wind_w;
    int win_xpos = 0;
    int win_ypos = 0;
    
    double m_aspectRatio = 1.0;
    float m_x_scale = 1;
    float m_y_scale = 1;

    GLint m_transformAttrib = 0;
    glm::mat4 m_transform_matrix = glm::scale( glm::mat4(1.0f), glm::vec3(m_x_scale, m_y_scale, 1.0f) );// glm::mat4(1.0f);

    
    bool m_should_close = false;

    bool m_update_transform_matrix = false;

    bool m_update_viewport = true;
    
    double time = glfwGetTime();
    double prevtime = time;
    double accumulator = 0;
    double accumulator_alpha = 0.1;
    
    

};
