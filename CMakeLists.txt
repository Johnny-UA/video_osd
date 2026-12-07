cmake_minimum_required(VERSION 3.16)
project(video_osd LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenCV REQUIRED COMPONENTS core imgproc videoio)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
find_package(Threads REQUIRED)

add_executable(video_osd
    src/main.cpp
    src/App.cpp
    src/CameraSource.cpp
    src/Renderer.cpp
)

target_include_directories(video_osd PRIVATE src)

target_link_libraries(video_osd PRIVATE
    ${OpenCV_LIBS}
    PkgConfig::SDL2
    Threads::Threads
)

target_compile_options(video_osd PRIVATE
    -Wall -Wextra
    $<$<NOT:$<CONFIG:Debug>>:-O3>
)

