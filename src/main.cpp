#include "App.hpp"
#include <csignal>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
volatile std::sig_atomic_t g_stop_requested = 0;

void signal_handler(int) {
    g_stop_requested = 1;
}

bool parse_int(const char* arg, int& out) {
    try {
        std::string s(arg);
        size_t pos = 0;
        int val = std::stoi(s, &pos);
        if (pos != s.size()) {
            return false;
        }
        out = val;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog << " [device_index [width height [fps]]]\n";
}
} // namespace

int main(int argc, char** argv) {
    AppConfig cfg;

    if (argc == 2 && (std::string(argv[1]) == "-h" || std::string(argv[1]) == "--help")) {
        print_usage(argv[0]);
        return 0;
    }
    if (argc == 3 || argc > 5) {
        print_usage(argv[0]);
        return 1;
    }
    if (argc >= 2 && (!parse_int(argv[1], cfg.camera.device_index) || cfg.camera.device_index < 0)) {
        std::cerr << "Invalid device_index: " << argv[1] << "\n";
        return 1;
    }
    if (argc >= 4) {
        if (!parse_int(argv[2], cfg.camera.width) || cfg.camera.width <= 0 ||
            !parse_int(argv[3], cfg.camera.height) || cfg.camera.height <= 0) {
            std::cerr << "Invalid resolution: " << argv[2] << "x" << argv[3] << "\n";
            return 1;
        }
    }
    if (argc == 5 && (!parse_int(argv[4], cfg.camera.fps) || cfg.camera.fps <= 0)) {
        std::cerr << "Invalid fps: " << argv[4] << "\n";
        return 1;
    }

    struct sigaction sa{};
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    App app(cfg);
    return app.run(&g_stop_requested);
}

