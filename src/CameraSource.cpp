#include "CameraSource.hpp"
#include <iostream>

CameraSource::CameraSource(const CameraConfig& cfg, FrameSlot& slot)
    : slot_(slot) {
    if (!cap_.open(cfg.device_index, cv::CAP_V4L2)) {
        std::cerr << "[CameraSource] Failed to open /dev/video" << cfg.device_index << "\n";
        return;
    }

    cap_.set(cv::CAP_PROP_BUFFERSIZE, 2);
    cap_.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
    cap_.set(cv::CAP_PROP_FRAME_WIDTH, cfg.width);
    cap_.set(cv::CAP_PROP_FRAME_HEIGHT, cfg.height);
    cap_.set(cv::CAP_PROP_FPS, cfg.fps);

    int fourcc = static_cast<int>(cap_.get(cv::CAP_PROP_FOURCC));
    char fourcc_str[5] = {
        static_cast<char>(fourcc & 0xFF),
        static_cast<char>((fourcc >> 8) & 0xFF),
        static_cast<char>((fourcc >> 16) & 0xFF),
        static_cast<char>((fourcc >> 24) & 0xFF),
        '\0'
    };

    std::cout << "[CameraSource] Opened "
              << cap_.get(cv::CAP_PROP_FRAME_WIDTH) << "x"
              << cap_.get(cv::CAP_PROP_FRAME_HEIGHT) << " @ "
              << cap_.get(cv::CAP_PROP_FPS) << " FPS | FOURCC: "
              << fourcc_str << "\n";

    opened_ = true;
    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&CameraSource::capture_loop, this);
}

CameraSource::~CameraSource() {
    stop();
}

void CameraSource::stop() {
    if (running_.exchange(false, std::memory_order_acq_rel)) {
        slot_.stop();
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (cap_.isOpened()) {
        cap_.release();
    }
}

void CameraSource::capture_loop() {
    auto last_grab = std::chrono::steady_clock::now();
    double cap_fps = 0.0;
        cv::Mat bgr;

    while (running_.load(std::memory_order_acquire)) {
        if (!cap_.grab()) {
            std::cerr << "[CameraSource] grab() failed or stream ended.\n";
            slot_.stop();
            break;
        }

        auto t_cap = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(t_cap - last_grab).count();
        last_grab = t_cap;
        if (dt > 0.0) {
            cap_fps = (cap_fps == 0.0) ? (1.0 / dt) : (0.9 * cap_fps + 0.1 * (1.0 / dt));
        }
        if (cap_.retrieve(bgr) && !bgr.empty()) {
            slot_.push(std::move(bgr), t_cap, cap_fps);
	}
    }
}

