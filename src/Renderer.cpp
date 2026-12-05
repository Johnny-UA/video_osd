#include "Renderer.hpp"
#include <opencv2/core.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>

Renderer::Renderer(std::string window_name, bool fullscreen)
    : win_name_(std::move(window_name)),
      fullscreen_(fullscreen) {}

Renderer::~Renderer() {
    if (!window_open_) {
        return;
    }
    try {
        if (cv::getWindowProperty(win_name_, cv::WND_PROP_VISIBLE) >= 0.0) {
            cv::destroyWindow(win_name_);
        }
    } catch (const cv::Exception&) {
    }
    window_open_ = false;
}

bool Renderer::init() {
    if (window_open_) {
        return true;
    }
    try {
        cv::namedWindow(win_name_, cv::WINDOW_NORMAL);
        if (fullscreen_) {
            cv::setWindowProperty(win_name_, cv::WND_PROP_FULLSCREEN, cv::WINDOW_FULLSCREEN);
        }
        window_open_ = true;
        return true;
    } catch (const cv::Exception& e) {
        std::cerr << "[Renderer] Failed to create window: " << e.what() << "\n";
        window_open_ = false;
        return false;
    }
}

bool Renderer::poll_events() {
    if (!window_open_) {
        return false;
    }
    try {
        int key = cv::waitKey(1);
        if (key != -1) {
            int ch = key & 0xFF;
            if (ch == 'q' || ch == 'Q' || ch == 27) {
                return false;
            }
        }
        if (cv::getWindowProperty(win_name_, cv::WND_PROP_VISIBLE) < 1.0) {
            window_open_ = false;
            return false;
        }
        return true;
    } catch (const cv::Exception&) {
        window_open_ = false;
        return false;
    }
}

bool Renderer::render(Frame& frame) {
    if (!window_open_ || frame.image.empty()) {
        return poll_events();
    }

    auto now = std::chrono::steady_clock::now();

    if (last_render_.time_since_epoch().count() > 0) {
        double dt = std::chrono::duration<double>(now - last_render_).count();
        if (dt > 1e-4) {
            double inst_fps = 1.0 / dt;
            // Smooth frame-time jitter in the displayed render rate.
            double alpha = 1.0 - std::exp(-dt / 0.5);
            render_fps_ = (render_fps_ == 0.0) ? inst_fps
                                               : ((1.0 - alpha) * render_fps_ + alpha * inst_fps);
        }
    }
    last_render_ = now;

    // Measure end-to-end latency from capture timestamp to rendering.
    double latency_ms = std::max(
        0.0, std::chrono::duration<double, std::milli>(now - frame.capture_time).count());

    try {
        draw_osd(frame.image, frame, latency_ms);
        cv::imshow(win_name_, frame.image);
        waiting_overlay_shown_ = false;
    } catch (const cv::Exception& e) {
        std::cerr << "[Renderer] Render error: " << e.what() << "\n";
        return false;
    }

    return poll_events();
}

bool Renderer::show_waiting(cv::Mat& last_image) {
    if (!window_open_) {
        return false;
    }

    // Draw once per outage; render() clears this flag when frames resume.
    if (!waiting_overlay_shown_) {
        if (last_image.empty()) {
            last_image = cv::Mat::zeros(720, 1280, CV_8UC3);
        } else if (last_image.channels() == 1) {
            cv::cvtColor(last_image, last_image, cv::COLOR_GRAY2BGR);
        }

        const std::string message = "Waiting for camera...";
        const int font = cv::FONT_HERSHEY_SIMPLEX;
        const double scale = std::clamp(last_image.cols / 1200.0, 0.6, 1.2);
        const int thickness = std::max(2, static_cast<int>(scale * 2));
        int baseline = 0;
        const cv::Size text_size = cv::getTextSize(message, font, scale, thickness, &baseline);
        const cv::Point origin((last_image.cols - text_size.width) / 2,
                               (last_image.rows + text_size.height) / 2);

        try {
            cv::putText(last_image, message, origin, font, scale,
                        cv::Scalar(0, 0, 255), thickness, cv::LINE_AA);
            cv::imshow(win_name_, last_image);
            waiting_overlay_shown_ = true;
        } catch (const cv::Exception& e) {
            std::cerr << "[Renderer] Waiting overlay error: " << e.what() << "\n";
            return false;
        }
    }

    return poll_events();
}

void Renderer::draw_osd(cv::Mat& image, const Frame& frame, double latency_ms) const {
    if (image.cols < 40 || image.rows < 40) {
        return;
    }

    std::ostringstream line1;
    line1 << image.cols << "x" << image.rows
          << " | Cap: " << std::fixed << std::setprecision(1) << frame.capture_fps << " fps"
          << " | Render: " << render_fps_ << " fps";

    std::ostringstream line2;
    line2 << "Latency: " << std::fixed << std::setprecision(1) << latency_ms << " ms"
          << " | Dropped: " << frame.dropped_total;

    const std::string text1 = line1.str();
    const std::string text2 = line2.str();

    const int font = cv::FONT_HERSHEY_SIMPLEX;
    const double scale = std::clamp(image.cols / 1600.0, 0.35, 0.8);
    const int thickness = (scale < 0.55) ? 1 : 2;
    const int margin = std::max(8, static_cast<int>(20 * scale));
    const int pad = std::max(4, static_cast<int>(8 * scale));
    const int line_gap = std::max(6, static_cast<int>(10 * scale));

    int baseline1 = 0;
    int baseline2 = 0;
    cv::Size sz1 = cv::getTextSize(text1, font, scale, thickness, &baseline1);
    cv::Size sz2 = cv::getTextSize(text2, font, scale, thickness, &baseline2);

    const int box_w = std::min(std::max(sz1.width, sz2.width) + 2 * pad, image.cols - margin);
    const int box_h = sz1.height + sz2.height + line_gap + baseline2 + 2 * pad;
    if (box_w > 0 && box_h > 0 && margin + box_h <= image.rows) {
        cv::Rect bg(margin, margin, box_w, box_h);
        cv::rectangle(image, bg, cv::Scalar(0, 0, 0), cv::FILLED);
    }

    const cv::Scalar color1 = (image.channels() == 1) ? cv::Scalar(255) : cv::Scalar(0, 255, 0);
    const cv::Scalar color2 = (image.channels() == 1) ? cv::Scalar(220) : cv::Scalar(0, 255, 255);

    const cv::Point org1(margin + pad, margin + pad + sz1.height);
    const cv::Point org2(margin + pad, org1.y + line_gap + sz2.height);

    cv::putText(image, text1, org1, font, scale, color1, thickness, cv::LINE_AA);
    cv::putText(image, text2, org2, font, scale, color2, thickness, cv::LINE_AA);
}

