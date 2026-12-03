#include "App.hpp"
#include <csignal>
#include <string>

namespace {
App* g_app = nullptr;

void signal_handler(int) {
    if (g_app) {
        g_app->stop();
    }
}
} // namespace

int main(int argc, char** argv) {
    AppConfig cfg;
    if (argc > 1) cfg.camera.device_index = std::stoi(argv[1]);
    if (argc > 3) {
        cfg.camera.width = std::stoi(argv[2]);
        cfg.camera.height = std::stoi(argv[3]);
    }
    if (argc > 4) cfg.camera.fps = std::stoi(argv[4]);

    App app(cfg);
    g_app = &app;
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    int ret = app.run();
    g_app = nullptr;
    return ret;
}

