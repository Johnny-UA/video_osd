# Video OSD

A Linux camera viewer that displays live video with capture statistics and latency information. It is intended for Raspberry Pi OS, including direct display from a local console.

## Requirements

- Linux with a V4L2 camera, such as a USB UVC camera
- C++17 compiler and CMake 3.16 or newer
- `pkg-config`
- OpenCV development libraries (`core`, `imgproc`, and `videoio`)
- SDL2 development libraries with the `sdl2` pkg-config module
- POSIX threads

On Debian or Raspberry Pi OS, install the build dependencies with:

```sh
sudo apt update
sudo apt install build-essential cmake pkg-config libopencv-dev libsdl2-dev
```

The account running the program must also have permission to access the selected `/dev/videoN` camera device.

## Build

From the repository root:

```sh
cmake -S . -B build
cmake --build build -j
```

The executable is created at `build/video_osd`.

## Run

Run with the defaults (camera 0, 1280×720, 30 FPS):

```sh
./build/video_osd
```

Select a camera and request a different mode:

```sh
./build/video_osd --device 1 --width 1920 --height 1080 --fps 30
```

All parameters are optional. Use `--help` to print the available options:

```sh
./build/video_osd --help
```

The device number selects `/dev/videoN`. If the requested resolution is unavailable, the app chooses the closest mode reported by the camera. The startup log shows the opened resolution and camera-accepted frame rate; the OSD shows measured capture and render rates, latency, and dropped frames.

SDL selects its display backend automatically. Under a desktop compositor, the app opens a normal window using the available Wayland or X11 backend. From a local console without a compositor, SDL can use KMSDRM for direct display; the app uses fullscreen in that mode. The selected SDL backend is printed at startup. No `SDL_VIDEODRIVER` setting is normally needed. Direct KMSDRM output requires an SDL2 build with that backend and permission to access the display device.

If the camera is unavailable at startup or disconnects while running, the app displays a waiting message and retries every 500 ms. Press `q` or `Esc`, close the window, or press `Ctrl+C` to exit.

## Why V4L2, OpenCV, and SDL2?

- **V4L2** provides Linux-specific camera format and frame-size enumeration, frame-interval negotiation, and camera controls. This lets the app request MJPG modes and report what the camera accepts.
- **OpenCV** provides the V4L2 video-capture interface and image operations used to prepare frames and draw the OSD.
- **SDL2** presents frames and handles display events. Its video backends support both desktop windows and direct KMSDRM output, while using the same rendering path in the app.

## Possible bottlenecks (fixed) ✅

While analyzing possible bottlenecks, discovered BGRA conversion and SDL_UpdateTexture instead of SDL_LockTexture rendering -- optimized both.)
