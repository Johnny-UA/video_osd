#include "CameraSource.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/videodev2.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
void set_prop_checked(cv::VideoCapture& cap, int prop, double value, const char* name) {
    if (!cap.set(prop, value)) {
        std::cerr << "[CameraSource] Warning: failed to set " << name
                  << " to " << value << "\n";
    }
}

bool set_v4l2_frame_rate(int device_index, int requested_fps, double& actual_fps) {
    const std::string dev_path = "/dev/video" + std::to_string(device_index);
    const int fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        std::cerr << "[CameraSource] Warning: could not open " << dev_path
                  << " to configure frame rate: " << std::strerror(errno) << "\n";
        return false;
    }

    v4l2_streamparm parm{};
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    bool configured = false;
    if (::ioctl(fd, VIDIOC_G_PARM, &parm) < 0) {
        std::cerr << "[CameraSource] Warning: VIDIOC_G_PARM failed: "
                  << std::strerror(errno) << "\n";
    } else if (!(parm.parm.capture.capability & V4L2_CAP_TIMEPERFRAME)) {
        std::cerr << "[CameraSource] Warning: camera does not support setting a frame interval\n";
    } else {
        parm.parm.capture.timeperframe.numerator = 1;
        parm.parm.capture.timeperframe.denominator = static_cast<__u32>(requested_fps);
        if (::ioctl(fd, VIDIOC_S_PARM, &parm) < 0) {
            std::cerr << "[CameraSource] Warning: VIDIOC_S_PARM for " << requested_fps
                      << " FPS failed: " << std::strerror(errno) << "\n";
        } else {
            v4l2_streamparm negotiated{};
            negotiated.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            if (::ioctl(fd, VIDIOC_G_PARM, &negotiated) < 0) {
                std::cerr << "[CameraSource] Warning: could not read negotiated frame interval: "
                          << std::strerror(errno) << "\n";
            } else {
                const auto& interval = negotiated.parm.capture.timeperframe;
                if (interval.numerator != 0 && interval.denominator != 0) {
                    actual_fps = static_cast<double>(interval.denominator) /
                                 static_cast<double>(interval.numerator);
                    configured = true;
                }
            }
        }
    }

    ::close(fd);
    return configured;
}
} // namespace

CameraSource::CameraSource(const CameraConfig& cfg, FrameSlot& slot)
    : slot_(slot) {
    if (cfg.device_index < 0 || cfg.width <= 0 || cfg.height <= 0 || cfg.fps <= 0) {
        std::cerr << "[CameraSource] Invalid camera configuration\n";
        return;
    }

    if (!cap_.open(cfg.device_index, cv::CAP_V4L2)) {
        std::cerr << "[CameraSource] Failed to open /dev/video" << cfg.device_index << "\n";
        return;
    }

    // Lock constant FPS even in low light (disables exposure_dynamic_framerate)
    set_prop_checked(cap_, cv::CAP_PROP_AUTO_EXPOSURE, 3, "CAP_PROP_AUTO_EXPOSURE");
    const std::string dev_path = "/dev/video" + std::to_string(cfg.device_index);
    int fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd >= 0) {
        v4l2_control ctrl{};
        ctrl.id = V4L2_CID_EXPOSURE_AUTO_PRIORITY;
        ctrl.value = 0;
        if (::ioctl(fd, VIDIOC_S_CTRL, &ctrl) < 0) {
            std::cerr << "[CameraSource] Warning: VIDIOC_S_CTRL(V4L2_CID_EXPOSURE_AUTO_PRIORITY) failed: "
                      << std::strerror(errno) << "\n";
        }
        ::close(fd);
    } else {
        std::cerr << "[CameraSource] Warning: could not open " << dev_path
                  << " for V4L2 controls: " << std::strerror(errno) << "\n";
    }

    set_prop_checked(cap_, cv::CAP_PROP_BUFFERSIZE, 2, "CAP_PROP_BUFFERSIZE");
    set_prop_checked(cap_, cv::CAP_PROP_FOURCC,
                     cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), "CAP_PROP_FOURCC");
    set_prop_checked(cap_, cv::CAP_PROP_FRAME_WIDTH, cfg.width, "CAP_PROP_FRAME_WIDTH");
    set_prop_checked(cap_, cv::CAP_PROP_FRAME_HEIGHT, cfg.height, "CAP_PROP_FRAME_HEIGHT");
    set_prop_checked(cap_, cv::CAP_PROP_FPS, cfg.fps, "CAP_PROP_FPS");

    double negotiated_fps = cap_.get(cv::CAP_PROP_FPS);
    set_v4l2_frame_rate(cfg.device_index, cfg.fps, negotiated_fps);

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
              << cap_.get(cv::CAP_PROP_FRAME_HEIGHT) << " | requested FPS: "
              << cfg.fps << " | negotiated FPS: "
              << (negotiated_fps > 0.0 ? negotiated_fps : 0.0) << " | FOURCC: "
              << fourcc_str << "\n";

    if (negotiated_fps > 0.0 &&
        std::abs(negotiated_fps - cfg.fps) > cfg.fps * 0.01) {
        std::cerr << "[CameraSource] Warning: requested " << cfg.fps
                  << " FPS, camera negotiated " << negotiated_fps
                  << " FPS; continuing at the camera rate\n";
    }

    opened_ = true;
}

CameraSource::~CameraSource() {
    stop();
}

bool CameraSource::start() {
    std::lock_guard<std::mutex> lock(stop_mtx_);
    if (!opened_ || worker_.joinable()) {
        return false;
    }
    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&CameraSource::capture_loop, this);
    return true;
}

void CameraSource::stop() {
    std::lock_guard<std::mutex> lock(stop_mtx_);
    if (running_.exchange(false, std::memory_order_acq_rel)) {
        slot_.stop();
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (cap_.isOpened()) {
        cap_.release();
    }
    opened_ = false;
}

void CameraSource::capture_loop() {
    std::chrono::steady_clock::time_point last_grab{};
    bool has_last_grab = false;
    double cap_fps = 0.0;
    int consecutive_retrieve_failures = 0;
    constexpr int kMaxRetrieveFailures = 30;
    cv::Mat bgr;

    while (running_.load(std::memory_order_acquire)) {
        if (!cap_.grab()) {
            if (running_.load(std::memory_order_acquire)) {
                std::cerr << "[CameraSource] grab() failed or stream ended.\n";
                slot_.stop();
            }
            break;
        }

        if (!running_.load(std::memory_order_acquire)) {
            break;
        }

        auto t_cap = std::chrono::steady_clock::now();

        if (!cap_.retrieve(bgr) || bgr.empty()) {
            consecutive_retrieve_failures++;
            if (consecutive_retrieve_failures == 1 ||
                consecutive_retrieve_failures >= kMaxRetrieveFailures) {
                std::cerr << "[CameraSource] retrieve() failed or returned empty frame ("
                          << consecutive_retrieve_failures << ").\n";
            }
            if (consecutive_retrieve_failures >= kMaxRetrieveFailures) {
                slot_.stop();
                break;
            }
            continue;
        }
        consecutive_retrieve_failures = 0;

        if (has_last_grab) {
            double dt = std::chrono::duration<double>(t_cap - last_grab).count();
            if (dt > 1e-4) {
                double inst_fps = 1.0 / dt;
                double alpha = 1.0 - std::exp(-dt / 0.5);
                cap_fps = (cap_fps == 0.0) ? inst_fps
                                           : ((1.0 - alpha) * cap_fps + alpha * inst_fps);
            }
        }
        last_grab = t_cap;
        has_last_grab = true;

        slot_.push(bgr, t_cap, cap_fps);
    }
}

