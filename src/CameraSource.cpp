#include "CameraSource.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/videodev2.h>
#include <limits>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

namespace {
void warn_if(bool enabled, const std::string& message) {
    if (enabled) {
        std::cerr << "[CameraSource] Warning: " << message << "\n";
    }
}

void set_prop_checked(cv::VideoCapture& cap,
                      int prop,
                      double value,
                      const char* name,
                      bool log_warning = true) {
    if (!cap.set(prop, value) && log_warning) {
        std::cerr << "[CameraSource] Warning: failed to set " << name
                  << " to " << value << "\n";
    }
}

struct CameraMode {
    int width = 0;
    int height = 0;
    double fps = 0.0;
    bool device_openable = false;
    bool resolution_known = false;
};

struct ResolutionCandidate {
    __u32 width = 0;
    __u32 height = 0;
    double aspect_error = std::numeric_limits<double>::infinity();
    uint64_t area_error = std::numeric_limits<uint64_t>::max();
    uint64_t area = 0;
};

void consider_resolution(ResolutionCandidate& best,
                         __u32 width,
                         __u32 height,
                         int requested_width,
                         int requested_height) {
    if (width == 0 || height == 0) {
        return;
    }

    const double requested_aspect = static_cast<double>(requested_width) / requested_height;
    const double aspect = static_cast<double>(width) / height;
    const double aspect_error = std::abs(aspect - requested_aspect);
    const uint64_t area = static_cast<uint64_t>(width) * height;
    const uint64_t requested_area = static_cast<uint64_t>(requested_width) * requested_height;
    const uint64_t area_error = (area > requested_area) ? area - requested_area
                                                        : requested_area - area;

    // Preserve the requested aspect ratio first, then choose the closest pixel count.
    if (aspect_error < best.aspect_error ||
        (aspect_error == best.aspect_error && area_error < best.area_error) ||
        (aspect_error == best.aspect_error && area_error == best.area_error && area < best.area)) {
        best = {width, height, aspect_error, area_error, area};
    }
}

void add_grid_neighbors(std::vector<__u32>& values,
                        long double target,
                        __u32 minimum,
                        __u32 maximum,
                        __u32 step) {
    if (minimum > maximum) {
        return;
    }
    step = std::max<__u32>(step, 1);
    target = std::clamp(target, static_cast<long double>(minimum),
                        static_cast<long double>(maximum));
    const long double offset = (target - minimum) / step;
    const uint64_t lower_index = static_cast<uint64_t>(std::floor(offset));
    const uint64_t max_index = (maximum - minimum) / step;
    const uint64_t upper_index = std::min(lower_index + 1, max_index);
    values.push_back(minimum + static_cast<__u32>(lower_index * step));
    values.push_back(minimum + static_cast<__u32>(upper_index * step));
    values.push_back(minimum);
    values.push_back(maximum);
}

ResolutionCandidate find_closest_resolution(int fd, int requested_width, int requested_height) {
    ResolutionCandidate best;
    v4l2_frmsizeenum size{};
    // Frame-size support depends on pixel format.
    size.pixel_format = V4L2_PIX_FMT_MJPEG;

    for (__u32 index = 0;; ++index) {
        size.index = index;
        if (::ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size) < 0) {
            if (errno != EINVAL) {
                std::cerr << "[CameraSource] Warning: VIDIOC_ENUM_FRAMESIZES failed: "
                          << std::strerror(errno) << "\n";
            }
            break;
        }

        if (size.type == V4L2_FRMSIZE_TYPE_DISCRETE) {
            consider_resolution(best, size.discrete.width, size.discrete.height,
                                requested_width, requested_height);
            continue;
        }

        if (size.type != V4L2_FRMSIZE_TYPE_STEPWISE &&
            size.type != V4L2_FRMSIZE_TYPE_CONTINUOUS) {
            continue;
        }

        const auto& range = size.stepwise;
        if (range.min_width == 0 || range.min_height == 0 ||
            range.min_width > range.max_width || range.min_height > range.max_height) {
            continue;
        }
        const __u32 step_width = (size.type == V4L2_FRMSIZE_TYPE_CONTINUOUS)
                                     ? 1 : std::max<__u32>(range.step_width, 1);
        const __u32 step_height = (size.type == V4L2_FRMSIZE_TYPE_CONTINUOUS)
                                      ? 1 : std::max<__u32>(range.step_height, 1);
        const uint64_t width_count =
            (static_cast<uint64_t>(range.max_width) - range.min_width) / step_width + 1;
        std::vector<__u32> widths;
        if (width_count <= 1000000) {
            widths.reserve(static_cast<size_t>(width_count));
            for (uint64_t w = range.min_width; w <= range.max_width; w += step_width) {
                widths.push_back(static_cast<__u32>(w));
            }
        } else {
            // Avoid enumerating impractically large ranges; test widths near likely optima.
            const long double aspect = static_cast<long double>(requested_width) / requested_height;
            const long double area = static_cast<long double>(requested_width) * requested_height;
            add_grid_neighbors(widths, requested_width, range.min_width, range.max_width, step_width);
            add_grid_neighbors(widths, aspect * range.min_height,
                               range.min_width, range.max_width, step_width);
            add_grid_neighbors(widths, aspect * range.max_height,
                               range.min_width, range.max_width, step_width);
            add_grid_neighbors(widths, std::sqrt(area * aspect),
                               range.min_width, range.max_width, step_width);
            add_grid_neighbors(widths, area / range.min_height,
                               range.min_width, range.max_width, step_width);
            add_grid_neighbors(widths, area / range.max_height,
                               range.min_width, range.max_width, step_width);
        }

        const long double requested_aspect =
            static_cast<long double>(requested_width) / requested_height;
        const long double requested_area =
            static_cast<long double>(requested_width) * requested_height;
        for (const __u32 width : widths) {
            std::vector<__u32> heights;
            add_grid_neighbors(heights, requested_height,
                               range.min_height, range.max_height, step_height);
            add_grid_neighbors(heights, width / requested_aspect,
                               range.min_height, range.max_height, step_height);
            add_grid_neighbors(heights, requested_area / width,
                               range.min_height, range.max_height, step_height);
            for (const __u32 height : heights) {
                consider_resolution(best, width, height, requested_width, requested_height);
            }
        }
    }

    return best;
}

CameraMode configure_v4l2_mode(int device_index,
                               int requested_width,
                               int requested_height,
                               int requested_fps,
                               bool log_warnings) {
    CameraMode mode;
    const std::string dev_path = "/dev/video" + std::to_string(device_index);
    const int fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        warn_if(log_warnings, "could not open " + dev_path +
                                  " to query camera modes: " + std::strerror(errno));
        return mode;
    }
    mode.device_openable = true;

    v4l2_fmtdesc format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    bool supports_mjpg = false;
    for (__u32 index = 0;; ++index) {
        format.index = index;
        if (::ioctl(fd, VIDIOC_ENUM_FMT, &format) < 0) {
            if (errno != EINVAL) {
                warn_if(log_warnings, "VIDIOC_ENUM_FMT failed: " + std::string(std::strerror(errno)));
            }
            break;
        }
        if (format.pixelformat == V4L2_PIX_FMT_MJPEG) {
            supports_mjpg = true;
            break;
        }
    }

    if (supports_mjpg) {
        const ResolutionCandidate closest =
            find_closest_resolution(fd, requested_width, requested_height);
        if (closest.width != 0 && closest.height != 0) {
            v4l2_format selected{};
            selected.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            selected.fmt.pix.width = closest.width;
            selected.fmt.pix.height = closest.height;
            selected.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
            selected.fmt.pix.field = V4L2_FIELD_ANY;
            if (::ioctl(fd, VIDIOC_S_FMT, &selected) < 0) {
                warn_if(log_warnings, "VIDIOC_S_FMT failed: " + std::string(std::strerror(errno)));
            } else if (selected.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG) {
                warn_if(log_warnings, "camera did not accept MJPG format; letting OpenCV select a resolution");
            } else {
                mode.width = static_cast<int>(selected.fmt.pix.width);
                mode.height = static_cast<int>(selected.fmt.pix.height);
                mode.resolution_known = true;
            }
        } else {
            warn_if(log_warnings, "camera did not enumerate MJPG frame sizes");
        }
    } else {
        warn_if(log_warnings, "camera did not enumerate MJPG format; letting OpenCV select a resolution");
    }

    v4l2_streamparm parm{};
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (::ioctl(fd, VIDIOC_G_PARM, &parm) < 0) {
        warn_if(log_warnings, "VIDIOC_G_PARM failed: " + std::string(std::strerror(errno)));
    } else if (!(parm.parm.capture.capability & V4L2_CAP_TIMEPERFRAME)) {
        warn_if(log_warnings, "camera does not support setting a frame interval");
    } else {
        parm.parm.capture.timeperframe.numerator = 1;
        parm.parm.capture.timeperframe.denominator = static_cast<__u32>(requested_fps);
        if (::ioctl(fd, VIDIOC_S_PARM, &parm) < 0) {
            warn_if(log_warnings, "VIDIOC_S_PARM for " + std::to_string(requested_fps) +
                                      " FPS failed: " + std::strerror(errno));
        } else {
            v4l2_streamparm negotiated{};
            negotiated.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            if (::ioctl(fd, VIDIOC_G_PARM, &negotiated) < 0) {
                warn_if(log_warnings, "could not read camera frame interval: " +
                                          std::string(std::strerror(errno)));
            } else {
                const auto& interval = negotiated.parm.capture.timeperframe;
                if (interval.numerator != 0 && interval.denominator != 0) {
                    mode.fps = static_cast<double>(interval.denominator) /
                               static_cast<double>(interval.numerator);
                }
            }
        }
    }

    ::close(fd);
    return mode;
}
} // namespace

CameraSource::CameraSource(const CameraConfig& cfg, FrameSlot& slot)
    : cfg_(cfg), slot_(slot) {
    config_valid_ = cfg_.device_index >= 0 && cfg_.width > 0 &&
                    cfg_.height > 0 && cfg_.fps > 0;
    if (!config_valid_) {
        std::cerr << "[CameraSource] Invalid camera configuration\n";
    }
}

bool CameraSource::open_camera(bool log_warnings, bool log_summary) {
    // Configure before OpenCV opens the device; some drivers reject a second handle's S_PARM.
    CameraMode camera_mode = configure_v4l2_mode(
        cfg_.device_index, cfg_.width, cfg_.height, cfg_.fps, log_warnings);
    if (!camera_mode.device_openable) {
        return false;
    }

    if (!cap_.open(cfg_.device_index, cv::CAP_V4L2)) {
        return false;
    }

    // Lock constant FPS even in low light (disables exposure_dynamic_framerate)
    set_prop_checked(cap_, cv::CAP_PROP_AUTO_EXPOSURE, 3, "CAP_PROP_AUTO_EXPOSURE", log_summary);
    const std::string dev_path = "/dev/video" + std::to_string(cfg_.device_index);
    int fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd >= 0) {
        v4l2_control ctrl{};
        ctrl.id = V4L2_CID_EXPOSURE_AUTO_PRIORITY;
        ctrl.value = 0;
        if (::ioctl(fd, VIDIOC_S_CTRL, &ctrl) < 0) {
            warn_if(log_summary, "VIDIOC_S_CTRL(V4L2_CID_EXPOSURE_AUTO_PRIORITY) failed: " +
                                    std::string(std::strerror(errno)));
        }
        ::close(fd);
    } else {
        warn_if(log_summary, "could not open " + dev_path + " for V4L2 controls: " +
                                std::strerror(errno));
    }

    set_prop_checked(cap_, cv::CAP_PROP_BUFFERSIZE, 2, "CAP_PROP_BUFFERSIZE", log_summary);
    set_prop_checked(cap_, cv::CAP_PROP_FOURCC,
                     cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), "CAP_PROP_FOURCC", log_summary);
    const int selected_width = camera_mode.resolution_known ? camera_mode.width : cfg_.width;
    const int selected_height = camera_mode.resolution_known ? camera_mode.height : cfg_.height;
    set_prop_checked(cap_, cv::CAP_PROP_FRAME_WIDTH, selected_width, "CAP_PROP_FRAME_WIDTH", log_summary);
    set_prop_checked(cap_, cv::CAP_PROP_FRAME_HEIGHT, selected_height, "CAP_PROP_FRAME_HEIGHT", log_summary);
    set_prop_checked(cap_, cv::CAP_PROP_FPS, cfg_.fps, "CAP_PROP_FPS", log_summary);

    if (camera_mode.fps <= 0.0) {
        camera_mode.fps = cap_.get(cv::CAP_PROP_FPS);
    }

    int fourcc = static_cast<int>(cap_.get(cv::CAP_PROP_FOURCC));
    char fourcc_str[5] = {
        static_cast<char>(fourcc & 0xFF),
        static_cast<char>((fourcc >> 8) & 0xFF),
        static_cast<char>((fourcc >> 16) & 0xFF),
        static_cast<char>((fourcc >> 24) & 0xFF),
        '\0'
    };

    const int actual_width = static_cast<int>(cap_.get(cv::CAP_PROP_FRAME_WIDTH));
    const int actual_height = static_cast<int>(cap_.get(cv::CAP_PROP_FRAME_HEIGHT));
    const double reported_fps = camera_mode.fps > 0.0 ? camera_mode.fps : 0.0;
    if (log_summary) {
        std::cout << "[CameraSource] Opened " << actual_width << "x" << actual_height
                  << " | requested resolution: " << cfg_.width << "x" << cfg_.height
                  << " | requested FPS: " << cfg_.fps << " | camera accepted FPS: "
                  << reported_fps << " | FOURCC: "
                  << fourcc_str << "\n";

        if (actual_width > 0 && actual_height > 0 &&
            (actual_width != cfg_.width || actual_height != cfg_.height)) {
            std::cerr << "[CameraSource] Warning: requested resolution " << cfg_.width << "x"
                      << cfg_.height << " is unavailable; using " << actual_width << "x"
                      << actual_height << "\n";
        }
        if (reported_fps > 0.0 && std::abs(reported_fps - cfg_.fps) > cfg_.fps * 0.01) {
            std::cerr << "[CameraSource] Warning: requested " << cfg_.fps
                      << " FPS, camera accepted " << reported_fps
                      << " FPS; actual capture rate may differ (see OSD)\n";
        }
    }

    return true;
}

CameraSource::~CameraSource() {
    stop();
}

bool CameraSource::start() {
    std::lock_guard<std::mutex> lock(stop_mtx_);
    if (!config_valid_ || worker_.joinable()) {
        return false;
    }
    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&CameraSource::capture_loop, this);
    return true;
}

void CameraSource::stop() {
    std::lock_guard<std::mutex> lock(stop_mtx_);
    running_.store(false, std::memory_order_release);
    slot_.stop();
    retry_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    if (cap_.isOpened()) {
        cap_.release();
    }
    connected_.store(false, std::memory_order_release);
}

bool CameraSource::wait_for_retry() {
    // Sleep between retries, but let stop() wake the worker immediately.
    std::unique_lock<std::mutex> lock(retry_mtx_);
    return !retry_cv_.wait_for(lock, std::chrono::milliseconds(500), [this]() {
        return !running_.load(std::memory_order_acquire);
    });
}

void CameraSource::capture_loop() {
    std::chrono::steady_clock::time_point last_grab{};
    bool has_last_grab = false;
    double cap_fps = 0.0;
    int consecutive_retrieve_failures = 0;
    constexpr int kMaxRetrieveFailures = 30;
    bool retry_wait = false;
    bool outage_reported = false;
    bool has_connected_once = false;
    bool settings_logged = false;
    cv::Mat bgr;

    while (running_.load(std::memory_order_acquire)) {
        if (retry_wait) {
            if (!wait_for_retry()) {
                break;
            }
            retry_wait = false;
        }

        if (!cap_.isOpened()) {
            const bool log_summary = !settings_logged;
            if (!open_camera(!outage_reported, log_summary)) {
                if (!outage_reported) {
                    std::cerr << "[CameraSource] Camera unavailable; retrying every 500 ms\n";
                    outage_reported = true;
                }
                retry_wait = true;
                continue;
            }
            settings_logged = true;
        }

        has_last_grab = false;
        cap_fps = 0.0;
        consecutive_retrieve_failures = 0;
        bool stream_failed = false;
        while (running_.load(std::memory_order_acquire)) {
            if (!cap_.grab()) {
                stream_failed = true;
                break;
            }

            if (!running_.load(std::memory_order_acquire)) {
                break;
            }

            auto t_cap = std::chrono::steady_clock::now();

            if (!cap_.retrieve(bgr) || bgr.empty()) {
                consecutive_retrieve_failures++;
                if (consecutive_retrieve_failures >= kMaxRetrieveFailures && !outage_reported) {
                    std::cerr << "[CameraSource] retrieve() failed or returned empty frame ("
                              << consecutive_retrieve_failures << ").\n";
                }
                if (consecutive_retrieve_failures >= kMaxRetrieveFailures) {
                    stream_failed = true;
                    break;
                }
                continue;
            }
            consecutive_retrieve_failures = 0;

            // Treat the camera as connected only after a frame is received.
            if (!connected_.exchange(true, std::memory_order_acq_rel)) {
                std::cout << (has_connected_once ? "[CameraSource] Camera reconnected\n"
                                                 : "[CameraSource] Camera connected\n");
                has_connected_once = true;
            }
            outage_reported = false;

            if (has_last_grab) {
                double dt = std::chrono::duration<double>(t_cap - last_grab).count();
                if (dt > 1e-4) {
                    double inst_fps = 1.0 / dt;
                    // Smooth timing jitter while still following sustained rate changes.
                    double alpha = 1.0 - std::exp(-dt / 0.5);
                    cap_fps = (cap_fps == 0.0) ? inst_fps
                                               : ((1.0 - alpha) * cap_fps + alpha * inst_fps);
                }
            }
            last_grab = t_cap;
            has_last_grab = true;

            slot_.push(bgr, t_cap, cap_fps);
        }

        if (!running_.load(std::memory_order_acquire)) {
            break;
        }
        if (stream_failed) {
            cap_.release();
            const bool was_connected = connected_.exchange(false, std::memory_order_acq_rel);
            if (was_connected || !outage_reported) {
                std::cerr << "[CameraSource] Video unavailable; retrying every 500 ms\n";
            }
            outage_reported = true;
            retry_wait = true;
        }
    }

    if (cap_.isOpened()) {
        cap_.release();
    }
    connected_.store(false, std::memory_order_release);
}

