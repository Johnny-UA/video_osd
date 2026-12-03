cmake_minimum_required(VERSION 3.16)
project(video_osd LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenCV REQUIRED COMPONENTS core imgproc highgui videoio)
find_package(Threads REQUIRED)

add_executable(video_osd src/main.cpp)

target_link_libraries(video_osd PRIVATE
    ${OpenCV_LIBS}
    Threads::Threads
)
