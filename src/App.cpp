#include "App.hpp"
#include <algorithm>

App::App(const AppConfig& cfg)
    : source_(cfg.camera, slot_),
      renderer_(cfg.window_name, cfg.fullscreen),
      idle_timeout_(std::clamp(3000 / std::max(cfg.camera.fps, 1), 60, 200)) {}

App::~App() {
    stop();
}

int App::run(const volatile std::sig_atomic_t* stop_flag) {
    if (!renderer_.init() || !source_.start()) {
        stop();
        return -1;
    }

    Frame frame;
    while (!(stop_flag && *stop_flag)) {
        PopStatus status = slot_.wait_pop_for(frame, idle_timeout_);
        if (status == PopStatus::Stopped) {
            break;
        }
        if (status == PopStatus::Timeout) {
            const bool keep_running = source_.is_connected()
                                          ? renderer_.poll_events()
                                          : renderer_.show_waiting(frame.image);
            if (!keep_running) {
                break;
            }
            continue;
        }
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

