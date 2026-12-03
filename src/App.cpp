#include "App.hpp"

App::App(const AppConfig& cfg)
    : source_(cfg.camera, slot_),
      renderer_(cfg.window_name, cfg.fullscreen) {}

App::~App() {
    stop();
}

int App::run() {
    if (!source_.is_open()) {
        return -1;
    }

    Frame frame;
    while (slot_.wait_pop(frame)) {
        if (!renderer_.render(frame)) {
            break;
        }
    }

    stop();
    return 0;
}

void App::stop() {
    slot_.stop();
    source_.stop();
}

