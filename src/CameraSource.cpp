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
void set_prop_checked(cv::VideoCapture& cap, int prop, double value, const char* name) {
    if (!cap.set(prop, value)) {
        std::cerr << "[CameraSource] Warning: failed to set " << name
                  << " to " << value << "\n";
    }
}

struct CameraMode {
    int width = 0;
    int height = 0;
    double fps = 0.0;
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
                               int requested_fps) {
    CameraMode mode;
    const std::string dev_path = "/dev/video" + std::to_string(device_index);
    const int fd = ::open(dev_path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        std::cerr << "[CameraSource] Warning: could not open " << dev_path
                  << " to query camera modes: " << std::strerror(errno) << "\n";
        return mode;
    }

    v4l2_fmtdesc format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    bool supports_mjpg = false;
    for (__u32 index = 0;; ++index) {
        format.index = index;
        if (::ioctl(fd, VIDIOC_ENUM_FMT, &format) < 0) {
            if (errno != EINVAL) {
                std::cerr << "[CameraSource] Warning: VIDIOC_ENUM_FMT failed: "
                          << std::strerror(errno) << "\n";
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
                std::cerr << "[CameraSource] Warning: VIDIOC_S_FMT failed: "
                          << std::strerror(errno) << "\n";
            } else if (selected.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG) {
                std::cerr << "[CameraSource] Warning: camera did not accept MJPG format; "
                             "letting OpenCV select a resolution\n";
            } else {
                mode.width = static_cast<int>(selected.fmt.pix.width);
                mode.height = static_cast<int>(selected.fmt.pix.height);
                mode.resolution_known = true;
            }
        } else {
            std::cerr << "[CameraSource] Warning: camera did not enumerate MJPG frame sizes\n";
        }
    } else {
        std::cerr << "[CameraSource] Warning: camera did not enumerate MJPG format; "
                     "letting OpenCV select a resolution\n";
    }

    v4l2_streamparm parm{};
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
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
                std::cerr << "[CameraSource] Warning: could not read camera frame interval: "
                          << std::strerror(errno) << "\n";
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
    : slot_(slot) {
    if (cfg.device_index < 0 || cfg.width <= 0 || cfg.height <= 0 || cfg.fps <= 0) {
        std::cerr << "[CameraSource] Invalid camera configuration\n";
        return;
    }

    // Configure before OpenCV opens the device; some drivers reject a second handle's S_PARM.
    CameraMode camera_mode = configure_v4l2_mode(
        cfg.device_index, cfg.width, cfg.height, cfg.fps);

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
    const int selected_width = camera_mode.resolution_known ? camera_mode.width : cfg.width;
    const int selected_height = camera_mode.resolution_known ? camera_mode.height : cfg.height;
    set_prop_checked(cap_, cv::CAP_PROP_FRAME_WIDTH, selected_width, "CAP_PROP_FRAME_WIDTH");
    set_prop_checked(cap_, cv::CAP_PROP_FRAME_HEIGHT, selected_height, "CAP_PROP_FRAME_HEIGHT");
    set_prop_checked(cap_, cv::CAP_PROP_FPS, cfg.fps, "CAP_PROP_FPS");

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
    std::cout << "[CameraSource] Opened " << actual_width << "x" << actual_height
              << " | requested resolution: " << cfg.width << "x" << cfg.height
              << " | requested FPS: " << cfg.fps << " | camera accepted FPS: "
              << reported_fps << " | FOURCC: "
              << fourcc_str << "\n";

    if (actual_width > 0 && actual_height > 0 &&
        (actual_width != cfg.width || actual_height != cfg.height)) {
        std::cerr << "[CameraSource] Warning: requested resolution " << cfg.width << "x"
                  << cfg.height << " is unavailable; using " << actual_width << "x"
                  << actual_height << "\n";
    }
    if (reported_fps > 0.0 && std::abs(reported_fps - cfg.fps) > cfg.fps * 0.01) {
        std::cerr << "[CameraSource] Warning: requested " << cfg.fps
                  << " FPS, camera accepted " << reported_fps
                  << " FPS; actual capture rate may differ (see OSD)\n";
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
}

