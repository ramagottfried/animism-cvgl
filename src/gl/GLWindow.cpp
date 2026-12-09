
#include "gl/GLWindow.hpp"
#include "gl/Transform2D.hpp"

using namespace std;

GLWindow::GLWindow()
{
    if( !glfwInit() )
    {
        cout << "Failed to initialize GLFW" << endl;
        
        // throw exception here?
        return;
    }
}

GLWindow::~GLWindow()
{
    if( m_shaderProgram )
        glDeleteProgram(m_shaderProgram);
    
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


bool GLWindow::setupWindow(int width, int height, std::string name, bool visible )
{
    cout << "setting up window " << name << " " << width <<  " " << height << endl;
    
    glfwWindowHint(GLFW_VISIBLE, visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_SAMPLES, 0);

    // 8-bit alpha channel: without it the drawing surface has none and shader alpha is discarded.
    glfwWindowHint(GLFW_ALPHA_BITS, 8);

    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GL_TRUE);

    glfwWindowHint(GLFW_DOUBLEBUFFER , 1);


#ifdef __APPLE__
    // GL 3.3
    glfwWindowHint( // required on Mac OS
        GLFW_OPENGL_FORWARD_COMPAT,
        GL_TRUE
        );
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
#elif __linux__
    // GL 4.6
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
#elif _WIN32
    // GL 3.2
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

    m_window = glfwCreateWindow( width, height, name.c_str(), NULL, NULL);
    if( m_window == NULL ){
        cout <<"Failed to open GLFW window. If you have an Intel GPU, they are not 3.3 compatible. Try the 2.1 version of the tutorials." << endl;
        glfwTerminate();
        m_window = nullptr;
        return false;
    }
    
    glfwMakeContextCurrent(m_window);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        std::cout << "Failed to initialize GLAD" << std::endl;
        glfwTerminate();
        m_window = nullptr;
        return false;
    }
    
    glfwSetInputMode(m_window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);

    // 2D with a controlled draw order: the depth test can discard fragments before blending.
    glDisable(GL_DEPTH_TEST);
    
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT,  GL_NICEST);
    

    glfwSetErrorCallback(context_error_callback);
    
    cout << "initializing gl with size " << width << " " << height << " " << m_window << endl;
    return true;
}
