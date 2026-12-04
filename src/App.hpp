#pragma once

#include "CameraSource.hpp"
#include "Frame.hpp"
#include "Renderer.hpp"
#include <chrono>
#include <csignal>
#include <string>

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

    int run(const volatile std::sig_atomic_t* stop_flag = nullptr);
    void stop();

private:
    FrameSlot slot_;
    CameraSource source_;
    Renderer renderer_;
    std::chrono::milliseconds idle_timeout_;
};

