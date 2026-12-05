#pragma once

#include "Frame.hpp"
#include <opencv2/videoio.hpp>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

struct CameraConfig {
    int device_index = 0;
    int width = 1280;
    int height = 720;
    int fps = 30;
};

class CameraSource {
public:
    CameraSource(const CameraConfig& cfg, FrameSlot& slot);
    ~CameraSource();

    CameraSource(const CameraSource&) = delete;
    CameraSource& operator=(const CameraSource&) = delete;

    bool is_connected() const noexcept { return connected_.load(std::memory_order_acquire); }
    bool start();
    void stop();

private:
    bool open_camera(bool log_warnings, bool log_summary);
    bool wait_for_retry();
    void capture_loop();

    CameraConfig cfg_;
    FrameSlot& slot_;
    cv::VideoCapture cap_;
    std::mutex stop_mtx_;
    std::mutex retry_mtx_;
    std::condition_variable retry_cv_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::thread worker_;
    bool config_valid_ = false;
};

