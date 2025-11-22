
#include "cvgl_MainProcess.hpp"
#include "cvglCVCamera.hpp"
#include "cvglDeckLinkCamera.hpp"
#include "cvglVideoPlayer.hpp"

cvgl_MainProcess app;

using namespace std;

// note: could make this a callback method in the context class, by using the logWindow system, see cvglCallbacks.cpp
void keyboardcallback(GLFWwindow *window, int key, int scanmode, int action, int mods)
{
    if( key == GLFW_KEY_F && action == GLFW_PRESS ) {
        app.context.enterFullScreen();
    } else if( key == GLFW_KEY_W && action == GLFW_PRESS ) {
        app.context.exitFullScreen();
    }
}
int main( void )
{
    std::cout << "hardware_concurrency " << std::thread::hardware_concurrency() << std::endl;
    std::string sendIp = "127.0.0.1";

    app.init(8888, 9999, sendIp); // receive, send, sendIP

    // --- provider list for cameras ---
    std::vector<std::shared_ptr<cvglCameraBase>> camera_providers;

    // Add all potential camera sources in order of preference.
    // The first one found will set the window size.
    #ifdef WITH_BLACKMAGIC
    camera_providers.push_back(std::make_shared<cvglDeckLinkCamera>(1));
    camera_providers.push_back(std::make_shared<cvglDeckLinkCamera>(2));
    #endif
    camera_providers.push_back(std::make_shared<cvglCVCamera>(0));

    // You can create and add the video player to the list as well.
    // Note: The hardcoded path is brittle. This would be a great candidate for a command-line argument!
    auto movie_player = std::make_shared<cvglVideoPlayer>();
    if (movie_player->loadFile("/Users/rgottfri/Documents/__rama/yarn-wire/4_moth-sun-to-end_HD.mov"))
    {
        camera_providers.push_back(movie_player);
    }


    bool window_is_setup = false;
    int camera_id_counter = 1; // Start camera IDs from 1 for clarity

    for (auto& cam : camera_providers)
    {
        if (cam->hasCamera())
        {
            std::cout << "Found a valid camera source: " << cam->getTypeName() << " with ID " << camera_id_counter << std::endl;

            // Use a lambda to capture the camera ID for the callback
            cam->setProcessFrameCallback([id = camera_id_counter](cv::UMat& mat) {
                app.processFrame(mat, id);
            });

            // If this is the first valid camera, it gets to define the window size.
            if (!window_is_setup)
            {
                app.context.setupWindow(cam->getWidth(), cam->getHeight());
                app.useCameraID(camera_id_counter); // Tell the app which camera is primary
                window_is_setup = true;
            }

            cam->start();
        }
        camera_id_counter++;
    }

    // If after checking all providers, no window was set up, then we have no video source.
    if (!window_is_setup)
    {
        std::cerr << "Error: No valid camera or video sources found. Exiting." << std::endl;
        app.close();
        return -1;
    }

    if( !app.loadShaders() )
    {
        cout << "failed to load shaders" << endl;
        return -1;
    }

    // start UDP server
    app.start();

    app.initObjs();
    app.initCues();

    cout << "starting draw loop " << endl;

    app.context.flip(1,0);

    MapOSC b;
    b.addMessage("/use/preprocess", 0);
   // b.addMessage("/camera/flip", 1, -1);
    app.receivedBundle(b);

    glfwSetKeyCallback(app.context.getWindow(), keyboardcallback );

    // main GL loop
    while( !app.context.shouldClose() )
    {
        app.draw();
    }

    app.close();

    return 0;
}


