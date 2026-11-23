
#include "cvglCallbacks.hpp"
#include "cvglContext.hpp"


// registry of windows for resize callback
std::unordered_map<GLFWwindow*, cvglContext*> windowReg;

void global_resize_callback( GLFWwindow* win, int w, int h)
{
    //std::cout << windowReg[win] << " " << win << " " << w << " " << h << std::endl;
    windowReg[win]->resize_callback(w, h);
}


void logWindow(GLFWwindow* win, cvglContext* context)
{
    //std::cout << "win ptr " << win << " " << context << std::endl;
    windowReg.emplace( win, context );
}
