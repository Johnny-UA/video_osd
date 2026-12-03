#include <opencv2/opencv.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

struct FrameSlot {
    std::mutex mtx;
    std::condition_variable cv;
    cv::Mat frame;
    double cap_fps = 0.0;
    uint64_t seq = 0;
    bool eof = false;
};

int main(int argc, char** argv) {
    int cam_idx = (argc > 1) ? std::stoi(argv[1]) : 0;

    cv::VideoCapture cap(cam_idx, cv::CAP_V4L2);
    if (!cap.isOpened()) {
        std::cerr << "Error: Could not open camera index " << cam_idx << "\n";
        return -1;
    }

    // Disable dynamic framerate (UVC auto-exposure priority = 0 locks constant FPS)
    cap.set(cv::CAP_PROP_AUTO_EXPOSURE, 3); // 3 = aperture priority (auto exposure)
    system("v4l2-ctl -d /dev/video0 --set-ctrl=exposure_dynamic_framerate=0");

    cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
    cap.set(cv::CAP_PROP_FRAME_WIDTH, 1280);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, 720);
    cap.set(cv::CAP_PROP_FPS, 30);

    FrameSlot shared;
    std::atomic<bool> running{true};

    // Thread 1: Camera Capture Producer
    std::thread capture_thread([&]() {
        cv::Mat raw;
        auto last = std::chrono::steady_clock::now();
        double fps = 0.0;

        while (running.load(std::memory_order_relaxed)) {
            if (!cap.read(raw) || raw.empty()) {
                std::lock_guard<std::mutex> lock(shared.mtx);
                shared.eof = true;
                shared.cv.notify_all();
                break;
            }

            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - last).count();
            last = now;
            if (dt > 0.0) fps = (fps == 0.0) ? (1.0 / dt) : (0.9 * fps + 0.1 * (1.0 / dt));

            {
                std::lock_guard<std::mutex> lock(shared.mtx);
                // std::swap avoids deep-copying pixel buffers; allocate a fresh header next loop
                shared.frame = std::move(raw);
                shared.cap_fps = fps;
                shared.seq++;
            }
            shared.cv.notify_one();
        }
    });

    // Thread 2 (Main Thread): Processing & Display Consumer
    const std::string win_name = "Video OSD";
    cv::namedWindow(win_name, cv::WINDOW_NORMAL);

    uint64_t last_seq = 0;
    auto last_render = std::chrono::steady_clock::now();
    double render_fps = 0.0;

    while (running.load(std::memory_order_relaxed)) {
        cv::Mat frame;
        double cap_fps = 0.0;

        {
            std::unique_lock<std::mutex> lock(shared.mtx);
            shared.cv.wait(lock, [&]() {
                return shared.seq != last_seq || shared.eof || !running.load();
            });

            if (shared.eof || !running.load()) break;

            frame = std::move(shared.frame);
            cap_fps = shared.cap_fps;
            last_seq = shared.seq;
        }

        // --- Drop YOLO26 inference + bounding box drawing here ---

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - last_render).count();
        last_render = now;
        if (dt > 0.0) render_fps = (render_fps == 0.0) ? (1.0 / dt) : (0.9 * render_fps + 0.1 * (1.0 / dt));

        std::ostringstream osd;
        osd << frame.cols << "x" << frame.rows
            << " | Cap: " << std::fixed << std::setprecision(1) << cap_fps << " fps"
            << " | Render: " << render_fps << " fps";

        cv::putText(frame, osd.str(), {20, 40},
                    cv::FONT_HERSHEY_SIMPLEX, 0.85, {0, 255, 0}, 2);

        cv::imshow(win_name, frame);
        int key = cv::waitKey(1);
        if (key == 'q' || key == 27) {
            running.store(false);
            shared.cv.notify_all();
            break;
        }
    }

    running.store(false);
    shared.cv.notify_all();
    if (capture_thread.joinable()) capture_thread.join();
    cap.release();
    cv::destroyAllWindows();

    return 0;
}

