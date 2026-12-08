#include "Renderer.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>

Renderer::Renderer(std::string window_name, bool fullscreen)
    : win_name_(std::move(window_name)),
      fullscreen_(fullscreen) {}

Renderer::~Renderer() {
    destroy_sdl_objects();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    window_open_ = false;
}

bool Renderer::init() {
    if (window_open_) {
        return true;
    }
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        std::cerr << "[Renderer] Failed to initialize SDL video: " << SDL_GetError() << "\n";
        return false;
    }

    const char* video_driver = SDL_GetCurrentVideoDriver();
    if (video_driver) {
        std::clog << "[Renderer] SDL video driver: " << video_driver << "\n";
    }

    Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    const bool direct_display = video_driver && SDL_strcasecmp(video_driver, "KMSDRM") == 0;
    if (fullscreen_ || direct_display) {
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    window_ = SDL_CreateWindow(win_name_.c_str(), SDL_WINDOWPOS_UNDEFINED,
                               SDL_WINDOWPOS_UNDEFINED, 1280, 720, flags);
    if (!window_) {
        std::cerr << "[Renderer] Failed to create SDL window: " << SDL_GetError() << "\n";
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    renderer_ = SDL_CreateRenderer(window_, -1,
                                   SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) {
        std::cerr << "[Renderer] Failed to create SDL renderer: " << SDL_GetError() << "\n";
        destroy_sdl_objects();
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    SDL_RendererInfo renderer_info{};
    if (SDL_GetRendererInfo(renderer_, &renderer_info) == 0) {
        for (Uint32 i = 0; i < renderer_info.num_texture_formats; ++i) {
            if (renderer_info.texture_formats[i] == SDL_PIXELFORMAT_BGR24) {
                bgr24_supported_ = true;
                break;
            }
        }
    } else {
        std::cerr << "[Renderer] Could not query SDL texture formats: "
                  << SDL_GetError() << "; using BGRA32\n";
    }
    if (!bgr24_supported_) {
        std::clog << "[Renderer] BGR24 textures unavailable; using BGRA32\n";
    }

    window_open_ = true;
    return true;
}

bool Renderer::poll_events() {
    if (!window_open_) {
        return false;
    }
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE) ||
            (event.type == SDL_KEYDOWN &&
             (event.key.keysym.sym == SDLK_q || event.key.keysym.sym == SDLK_ESCAPE))) {
            window_open_ = false;
            return false;
        }
    }
    return true;
}

bool Renderer::render(Frame& frame) {
    if (!window_open_ || frame.image.empty()) {
        return poll_events();
    }

    auto now = std::chrono::steady_clock::now();

    if (last_render_.time_since_epoch().count() > 0) {
        double dt = std::chrono::duration<double>(now - last_render_).count();
        if (dt > 1e-4) {
            double inst_fps = 1.0 / dt;
            // Smooth frame-time jitter in the displayed render rate.
            double alpha = 1.0 - std::exp(-dt / 0.5);
            render_fps_ = (render_fps_ == 0.0) ? inst_fps
                                               : ((1.0 - alpha) * render_fps_ + alpha * inst_fps);
        }
    }
    last_render_ = now;

    // Measure end-to-end latency from capture timestamp to rendering.
    double latency_ms = std::max(
        0.0, std::chrono::duration<double, std::milli>(now - frame.capture_time).count());

    try {
        draw_osd(frame.image, frame, latency_ms);
        waiting_overlay_shown_ = false;
    } catch (const cv::Exception& e) {
        std::cerr << "[Renderer] Render error: " << e.what() << "\n";
        return false;
    }

    if (!present(frame.image)) {
        return false;
    }
    return poll_events();
}

bool Renderer::show_waiting(cv::Mat& last_image) {
    if (!window_open_) {
        return false;
    }

    // Draw once per outage; render() clears this flag when frames resume.
    if (!waiting_overlay_shown_) {
        if (last_image.empty()) {
            last_image = cv::Mat::zeros(720, 1280, CV_8UC3);
        } else if (last_image.channels() == 1) {
            cv::cvtColor(last_image, last_image, cv::COLOR_GRAY2BGR);
        }

        const std::string message = "Waiting for camera...";
        const int font = cv::FONT_HERSHEY_SIMPLEX;
        const double scale = std::clamp(last_image.cols / 1200.0, 0.6, 1.2);
        const int thickness = std::max(2, static_cast<int>(scale * 2));
        int baseline = 0;
        const cv::Size text_size = cv::getTextSize(message, font, scale, thickness, &baseline);
        const cv::Point origin((last_image.cols - text_size.width) / 2,
                               (last_image.rows + text_size.height) / 2);

        try {
            cv::putText(last_image, message, origin, font, scale,
                        cv::Scalar(0, 0, 255), thickness, cv::LINE_AA);
            if (!present(last_image)) {
                return false;
            }
            waiting_overlay_shown_ = true;
        } catch (const cv::Exception& e) {
            std::cerr << "[Renderer] Waiting overlay error: " << e.what() << "\n";
            return false;
        }
    }

    return poll_events();
}

bool Renderer::present(const cv::Mat& image) {
    if (image.empty()) {
        return true;
    }

    cv::Mat converted;
    const cv::Mat* source = &image;
    if (image.depth() != CV_8U) {
        image.convertTo(converted, CV_MAKETYPE(CV_8U, image.channels()));
        source = &converted;
    }

    const bool can_upload_bgr24 = image.depth() == CV_8U &&
                                  image.channels() == 3 && bgr24_supported_;
    Uint32 requested_format = can_upload_bgr24 ? SDL_PIXELFORMAT_BGR24
                                                : SDL_PIXELFORMAT_BGRA32;

    if (source->channels() != 1 && source->channels() != 3 && source->channels() != 4) {
        std::cerr << "[Renderer] Unsupported frame channel count: "
                  << source->channels() << "\n";
        return false;
    }

    if (!texture_ || texture_width_ != image.cols || texture_height_ != image.rows ||
        texture_format_ != requested_format) {
        if (texture_) {
            SDL_DestroyTexture(texture_);
            texture_ = nullptr;
        }

        texture_ = SDL_CreateTexture(renderer_, requested_format, SDL_TEXTUREACCESS_STREAMING,
                                     image.cols, image.rows);
        if (!texture_ && requested_format == SDL_PIXELFORMAT_BGR24) {
            std::cerr << "[Renderer] BGR24 texture unavailable (" << SDL_GetError()
                      << "); using BGRA32 fallback\n";
            bgr24_supported_ = false;
            requested_format = SDL_PIXELFORMAT_BGRA32;
            texture_ = SDL_CreateTexture(renderer_, requested_format, SDL_TEXTUREACCESS_STREAMING,
                                         image.cols, image.rows);
        }

        if (!texture_) {
            std::cerr << "[Renderer] Failed to create frame texture: " << SDL_GetError() << "\n";
            texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
            texture_width_ = 0;
            texture_height_ = 0;
            return false;
        }

        Uint32 actual_format = SDL_PIXELFORMAT_UNKNOWN;
        if (SDL_QueryTexture(texture_, &actual_format, nullptr, nullptr, nullptr) != 0) {
            std::cerr << "[Renderer] Failed to query frame texture: " << SDL_GetError() << "\n";
            SDL_DestroyTexture(texture_);
            texture_ = nullptr;
            texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
            return false;
        }

        if (requested_format == SDL_PIXELFORMAT_BGR24 && actual_format != SDL_PIXELFORMAT_BGR24) {
            std::cerr << "[Renderer] SDL selected " << SDL_GetPixelFormatName(actual_format)
                      << " for BGR24; using BGRA32 fallback\n";
            SDL_DestroyTexture(texture_);
            texture_ = nullptr;
            bgr24_supported_ = false;
            requested_format = SDL_PIXELFORMAT_BGRA32;
            texture_ = SDL_CreateTexture(renderer_, requested_format, SDL_TEXTUREACCESS_STREAMING,
                                         image.cols, image.rows);
            if (texture_ &&
                SDL_QueryTexture(texture_, &actual_format, nullptr, nullptr, nullptr) != 0) {
                std::cerr << "[Renderer] Failed to query BGRA32 fallback texture: "
                          << SDL_GetError() << "\n";
                SDL_DestroyTexture(texture_);
                texture_ = nullptr;
            }
        }

        if (!texture_) {
            std::cerr << "[Renderer] Failed to create frame texture: " << SDL_GetError() << "\n";
            texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
            texture_width_ = 0;
            texture_height_ = 0;
            return false;
        }
        if (actual_format != requested_format) {
            std::cerr << "[Renderer] SDL texture format mismatch: requested "
                      << SDL_GetPixelFormatName(requested_format) << ", got "
                      << SDL_GetPixelFormatName(actual_format) << "\n";
            SDL_DestroyTexture(texture_);
            texture_ = nullptr;
            texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
            return false;
        }
        texture_format_ = actual_format;
        if (texture_format_ == SDL_PIXELFORMAT_BGR24) {
            std::clog << "[Renderer] Using BGR24 SDL texture\n";
        }
        texture_width_ = image.cols;
        texture_height_ = image.rows;
    }

    const cv::Mat* upload = source;
    if (texture_format_ == SDL_PIXELFORMAT_BGRA32) {
        switch (source->channels()) {
            case 1:
                cv::cvtColor(*source, upload_image_, cv::COLOR_GRAY2BGRA);
                break;
            case 3:
                cv::cvtColor(*source, upload_image_, cv::COLOR_BGR2BGRA);
                break;
            case 4:
                source->copyTo(upload_image_);
                break;
            default:
                return false;
        }
        upload = &upload_image_;
    }

    void* texture_pixels = nullptr;
    int texture_pitch = 0;
    if (SDL_LockTexture(texture_, nullptr, &texture_pixels, &texture_pitch) != 0) {
        std::cerr << "[Renderer] Failed to lock frame texture: " << SDL_GetError() << "\n";
        return false;
    }

    const size_t row_bytes = static_cast<size_t>(upload->cols) * upload->elemSize();
    if (texture_pitch < 0 || static_cast<size_t>(texture_pitch) < row_bytes) {
        SDL_UnlockTexture(texture_);
        std::cerr << "[Renderer] SDL texture pitch is smaller than the frame row\n";
        return false;
    }
    if (upload->isContinuous() && static_cast<size_t>(texture_pitch) == upload->step) {
        std::memcpy(texture_pixels, upload->data, row_bytes * upload->rows);
    } else {
        auto* destination = static_cast<Uint8*>(texture_pixels);
        for (int row = 0; row < upload->rows; ++row) {
            std::memcpy(destination + static_cast<size_t>(row) * texture_pitch,
                        upload->ptr(row), row_bytes);
        }
    }
    SDL_UnlockTexture(texture_);

    if (SDL_RenderClear(renderer_) != 0 ||
        SDL_RenderCopy(renderer_, texture_, nullptr, nullptr) != 0) {
        std::cerr << "[Renderer] Failed to draw frame: " << SDL_GetError() << "\n";
        return false;
    }
    SDL_RenderPresent(renderer_);
    return true;
}

void Renderer::destroy_sdl_objects() {
    if (texture_) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
    }
    texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    texture_width_ = 0;
    texture_height_ = 0;
}

void Renderer::draw_osd(cv::Mat& image, const Frame& frame, double latency_ms) const {
    if (image.cols < 40 || image.rows < 40) {
        return;
    }

    std::ostringstream line1;
    line1 << image.cols << "x" << image.rows
          << " | Cap: " << std::fixed << std::setprecision(1) << frame.capture_fps << " fps"
          << " | Render: " << render_fps_ << " fps";

    std::ostringstream line2;
    line2 << "Latency: " << std::fixed << std::setprecision(1) << latency_ms << " ms"
          << " | Dropped: " << frame.dropped_total;

    const std::string text1 = line1.str();
    const std::string text2 = line2.str();

    const int font = cv::FONT_HERSHEY_SIMPLEX;
    const double scale = std::clamp(image.cols / 1600.0, 0.35, 0.8);
    const int thickness = (scale < 0.55) ? 1 : 2;
    const int margin = std::max(8, static_cast<int>(20 * scale));
    const int pad = std::max(4, static_cast<int>(8 * scale));
    const int line_gap = std::max(6, static_cast<int>(10 * scale));

    int baseline1 = 0;
    int baseline2 = 0;
    cv::Size sz1 = cv::getTextSize(text1, font, scale, thickness, &baseline1);
    cv::Size sz2 = cv::getTextSize(text2, font, scale, thickness, &baseline2);

    const cv::Scalar color1 = (image.channels() == 1) ? cv::Scalar(255) : cv::Scalar(0, 255, 0);
    const cv::Scalar color2 = (image.channels() == 1) ? cv::Scalar(220) : cv::Scalar(0, 255, 255);

    const cv::Point org1(margin + pad, margin + pad + sz1.height);
    const cv::Point org2(margin + pad, org1.y + line_gap + sz2.height);

    const int outline_thickness = thickness + 2;
    cv::putText(image, text1, org1, font, scale, cv::Scalar(0, 0, 0), outline_thickness, cv::LINE_AA);
    cv::putText(image, text2, org2, font, scale, cv::Scalar(0, 0, 0), outline_thickness, cv::LINE_AA);
    cv::putText(image, text1, org1, font, scale, color1, thickness, cv::LINE_AA);
    cv::putText(image, text2, org2, font, scale, color2, thickness, cv::LINE_AA);
}

