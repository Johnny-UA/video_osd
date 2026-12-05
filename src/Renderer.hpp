#pragma once

#include "Frame.hpp"
#include <chrono>
#include <string>

class Renderer {
public:
    explicit Renderer(std::string window_name = "Video OSD", bool fullscreen = false);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init();
    bool render(Frame& frame);
    bool show_waiting(cv::Mat& last_image);
    bool poll_events();

private:
    void draw_osd(cv::Mat& image, const Frame& frame, double latency_ms) const;

    std::string win_name_;
    bool fullscreen_ = false;
    bool window_open_ = false;
    bool waiting_overlay_shown_ = false;
    std::chrono::steady_clock::time_point last_render_{};
    double render_fps_ = 0.0;
};

