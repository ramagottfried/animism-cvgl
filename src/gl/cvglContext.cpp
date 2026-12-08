
#include "cvglContext.hpp"
#include "Transform2D.hpp"

using namespace std;

cvglContext::cvglContext()
{
    // Initialise GLFW
    if( !glfwInit() )
    {
        cout << "Failed to initialize GLFW" << endl;
        
        // throw exception here?
        return;
    }
}

cvglContext::~cvglContext()
{
    if( m_shaderProgram )
        glDeleteProgram(m_shaderProgram);
    
    // Close OpenGL window and terminate GLFW
    glfwTerminate();
}



glm::ivec2 capToWorkArea(glm::ivec2 size)
{
    int wx = 0, wy = 0, ww = 0, wh = 0;
    if (GLFWmonitor *primary = glfwGetPrimaryMonitor())
        glfwGetMonitorWorkarea(primary, &wx, &wy, &ww, &wh);
    if (ww > 0 && wh > 0 && (size.x > ww || size.y > wh))
    {
        glm::vec4 r = fitRect(glm::vec2(size), glm::vec4(0, 0, ww, wh), Fit::Fit);
        return glm::ivec2(std::max(1, (int)std::floor(r.z)), std::max(1, (int)std::floor(r.w)));
    }
    return size;
}

void context_error_callback(int error, const char* description)
{
    fprintf(stderr, "Error: %s\n", description);
}


bool cvglContext::setupWindow(int width, int height, std::string name, bool visible )
{
    cout << "setting up window " << name << " " << width <<  " " << height << endl;
    
    glfwWindowHint(GLFW_VISIBLE, visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_SAMPLES, 0);

    // --- FIX: Request an 8-bit alpha channel for the framebuffer ---
    // This is crucial for transparency to work. Without it, the window's
    // drawing surface has no alpha component, and all alpha from shaders is discarded.
    glfwWindowHint(GLFW_ALPHA_BITS, 8);

    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GL_TRUE);

    glfwWindowHint(GLFW_DOUBLEBUFFER , 1);
  //  glfwWindowHint(GLFW_DEPTH_BITS, 24);
  //  glfwWindowHint(GLFW_STENCIL_BITS, 8);

   // std::string glsl_version = "";

#ifdef __APPLE__
    // GL 3.2 + GLSL 150
    // glsl_version = "#version 150";
    glfwWindowHint( // required on Mac OS
        GLFW_OPENGL_FORWARD_COMPAT,
        GL_TRUE
        );
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
#elif __linux__
    // GL 3.2 + GLSL 150
   // glsl_version = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
#elif _WIN32
    // GL 3.0 + GLSL 130
    glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
#endif


    {
        const glm::ivec2 capped = capToWorkArea(glm::ivec2(width, height));
        if (capped.x != width || capped.y != height)
        {
            width = capped.x;
            height = capped.y;
            cout << "[screen] window capped to " << width << "x" << height << endl;
        }
    }

    // Open a window and create its OpenGL context
    m_window = glfwCreateWindow( width, height, name.c_str(), NULL, NULL);
    if( m_window == NULL ){
        cout <<"Failed to open GLFW window. If you have an Intel GPU, they are not 3.3 compatible. Try the 2.1 version of the tutorials." << endl;
        glfwTerminate();
        m_window = nullptr;
        return false;
    }
    
    glfwMakeContextCurrent(m_window);

    // glad: load all OpenGL function pointers
    // ---------------------------------------
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        std::cout << "Failed to initialize GLAD" << std::endl;
        glfwTerminate();
        m_window = nullptr;
        return false;
    }
    
    // hide cursor
    glfwSetInputMode(m_window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);

    // --- FIX: Disable Depth Testing for 2D Rendering ---
    // For 2D rendering with controlled draw order, the depth test is not needed
    // and can interfere with alpha blending. It can cause fragments to be
    // discarded before the blending stage, making them appear opaque.
    glDisable(GL_DEPTH_TEST);
    
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    //glBlendFunc(GL_SRC_ALPHA, GL_ONE);
//    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT,  GL_NICEST);
    
    //glEnable(GL_FRAMEBUFFER_SRGB);

    glfwSetErrorCallback(context_error_callback);
    
    cout << "initializing gl with size " << width << " " << height << " " << m_window << endl;
    return true;
}
