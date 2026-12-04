#pragma once

#include "Frame.hpp"
#include <opencv2/videoio.hpp>
#include <atomic>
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

    bool is_open() const noexcept { return opened_; }
    bool start();
    void stop();

private:
    void capture_loop();

    FrameSlot& slot_;
    cv::VideoCapture cap_;
    std::mutex stop_mtx_;
    std::atomic<bool> running_{false};
    std::thread worker_;
    bool opened_ = false;
};

