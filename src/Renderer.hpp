#pragma once

#include "Frame.hpp"
#include <chrono>
#include <string>

class Renderer {
public:
    explicit Renderer(std::string window_name = "Video OSD", bool fullscreen = false);
    ~Renderer();

    bool render(Frame& frame);

private:
    void draw_osd(cv::Mat& image, const Frame& frame, double latency_ms) const;

    std::string win_name_;
    std::chrono::steady_clock::time_point last_render_{};
    double render_fps_ = 0.0;
};

