#pragma once

#include <opencv2/core/mat.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <utility>

struct Frame {
    cv::Mat image;
    std::chrono::steady_clock::time_point capture_time{};
    double capture_fps = 0.0;
    uint64_t seq = 0;
    uint64_t dropped_total = 0;
};

class FrameSlot {
public:
    void push(cv::Mat&& img,
              std::chrono::steady_clock::time_point capture_time,
              double capture_fps) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (has_unread_) {
                dropped_total_++;
            }
            latest_.image = std::move(img);
            latest_.capture_time = capture_time;
            latest_.capture_fps = capture_fps;
            latest_.seq = ++seq_;
            latest_.dropped_total = dropped_total_;
            has_unread_ = true;
        }
        cv_.notify_one();
    }

    bool wait_pop(Frame& out) {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait(lock, [this]() {
            return has_unread_ || stopped_;
        });

        if (stopped_ && !has_unread_) {
            return false;
        }

        out = std::move(latest_);
        has_unread_ = false;
        return true;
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
    uint64_t seq_ = 0;
    uint64_t dropped_total_ = 0;
    bool has_unread_ = false;
    bool stopped_ = false;
};

