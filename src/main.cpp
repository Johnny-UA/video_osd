#include "App.hpp"
#include <csignal>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>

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

void print_usage(std::ostream& out, const char* prog) {
    out << "Usage: " << prog << " [--device N] [--width N] [--height N] [--fps N]\n"
        << "  Defaults: --device 0, --width 1280, --height 720, --fps 30\n"
        << "Example: " << prog << " --device 0 --width 1280 --height 720 --fps 24\n";
}
} // namespace

int main(int argc, char** argv) {
    AppConfig cfg;

    // Let help succeed even when other arguments are invalid.
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "-h" || std::string(argv[i]) == "--help") {
            print_usage(std::cout, argv[0]);
            return 0;
        }
    }

    std::unordered_set<std::string> seen_options;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        int* target = nullptr;
        int minimum = 1;

        if (option == "--device") {
            target = &cfg.camera.device_index;
            minimum = 0;
        } else if (option == "--width") {
            target = &cfg.camera.width;
        } else if (option == "--height") {
            target = &cfg.camera.height;
        } else if (option == "--fps") {
            target = &cfg.camera.fps;
        } else {
            std::cerr << "Unknown option: " << option << "\n";
            print_usage(std::cerr, argv[0]);
            return 1;
        }

        if (!seen_options.insert(option).second) {
            std::cerr << "Option specified more than once: " << option << "\n";
            print_usage(std::cerr, argv[0]);
            return 1;
        }
        if (i + 1 >= argc) {
            std::cerr << "Missing value for " << option << "\n";
            print_usage(std::cerr, argv[0]);
            return 1;
        }

        int value = 0;
        if (!parse_int(argv[++i], value)) {
            std::cerr << "Invalid integer for " << option << ": " << argv[i] << "\n";
            print_usage(std::cerr, argv[0]);
            return 1;
        }
        if (value < minimum) {
            std::cerr << "Invalid value for " << option << ": " << value << "\n";
            print_usage(std::cerr, argv[0]);
            return 1;
        }
        *target = value;
    }

    struct sigaction sa{};
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    App app(cfg);
    return app.run(&g_stop_requested);
}

