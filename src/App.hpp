#pragma once

#include "CameraSource.hpp"
#include "Frame.hpp"
#include "Renderer.hpp"

struct AppConfig {
    CameraConfig camera;
    std::string window_name = "Video OSD";
    bool fullscreen = false;
};

class App {
public:
    explicit App(const AppConfig& cfg);
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    int run();
    void stop();

private:
    FrameSlot slot_;
    CameraSource source_;
    Renderer renderer_;
};

