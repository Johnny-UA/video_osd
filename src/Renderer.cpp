#include "Renderer.hpp"
#include <opencv2/highgui.hpp>
#include <opencv2/imgproc.hpp>
#include <iomanip>
#include <sstream>

Renderer::Renderer(std::string window_name, bool fullscreen)
    : win_name_(std::move(window_name)) {
    cv::namedWindow(win_name_, cv::WINDOW_NORMAL);
    if (fullscreen) {
        cv::setWindowProperty(win_name_, cv::WND_PROP_FULLSCREEN, cv::WINDOW_FULLSCREEN);
    }
}

Renderer::~Renderer() {
    cv::destroyWindow(win_name_);
}

bool Renderer::render(Frame& frame) {
    auto now = std::chrono::steady_clock::now();

    if (last_render_.time_since_epoch().count() > 0) {
        double dt = std::chrono::duration<double>(now - last_render_).count();
        if (dt > 0.0) {
            render_fps_ = (render_fps_ == 0.0) ? (1.0 / dt) : (0.9 * render_fps_ + 0.1 * (1.0 / dt));
        }
    }
    last_render_ = now;

    double latency_ms =
        std::chrono::duration<double, std::milli>(now - frame.capture_time).count();

    draw_osd(frame.image, frame, latency_ms);

    cv::imshow(win_name_, frame.image);
    int key = cv::waitKey(1);
    return (key != 'q' && key != 27);
}

void Renderer::draw_osd(cv::Mat& image, const Frame& frame, double latency_ms) const {
    std::ostringstream line1;
    line1 << image.cols << "x" << image.rows
          << " | Cap: " << std::fixed << std::setprecision(1) << frame.capture_fps << " fps"
          << " | Render: " << render_fps_ << " fps";

    std::ostringstream line2;
    line2 << "Latency: " << std::fixed << std::setprecision(1) << latency_ms << " ms"
          << " | Dropped: " << frame.dropped_total;

    cv::putText(image, line1.str(), {35, 45},
                cv::FONT_HERSHEY_SIMPLEX, 0.8, {0, 255, 0}, 2, cv::LINE_AA);
    cv::putText(image, line2.str(), {35, 80},
                cv::FONT_HERSHEY_SIMPLEX, 0.8, {0, 255, 255}, 2, cv::LINE_AA);
}

