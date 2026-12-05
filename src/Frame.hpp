#pragma once

#include <opencv2/core/mat.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <utility>

struct Frame {
    cv::Mat image;
    std::chrono::steady_clock::time_point capture_time{};
    double capture_fps = 0.0;
    uint64_t dropped_total = 0;
};

enum class PopStatus {
    Ready,
    Timeout,
    Stopped,
};

class FrameSlot {
public:
    // Keep only the newest frame; swapping Mats avoids copying image buffers.
    void push(cv::Mat& img,
              std::chrono::steady_clock::time_point capture_time,
              double capture_fps) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (has_unread_) {
                dropped_total_++;
            }
            std::swap(latest_.image, img);
            latest_.capture_time = capture_time;
            latest_.capture_fps = capture_fps;
            latest_.dropped_total = dropped_total_;
            has_unread_ = true;
        }
        cv_.notify_one();
    }

    PopStatus wait_pop_for(Frame& out, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait_for(lock, timeout, [this]() {
            return has_unread_ || stopped_;
        });

        if (stopped_ && !has_unread_) {
            return PopStatus::Stopped;
        }
        if (!has_unread_) {
            return PopStatus::Timeout;
        }

        std::swap(out.image, latest_.image);
        out.capture_time = latest_.capture_time;
        out.capture_fps = latest_.capture_fps;
        out.dropped_total = latest_.dropped_total;
        has_unread_ = false;
        return PopStatus::Ready;
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            stopped_ = true;
        }
        cv_.notify_all();
    }

private:
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    Frame latest_;
    uint64_t dropped_total_ = 0;
    bool has_unread_ = false;
    bool stopped_ = false;
};

