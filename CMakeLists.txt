cmake_minimum_required(VERSION 3.20)
project(Rads CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(Rads WIN32
    src/main.cpp
    src/ColorEngine.cpp
    src/Vibrance.cpp
    src/Profiles.cpp
    src/Overlay.cpp
    src/DisplayModes.cpp
    src/Rgb.cpp
    src/RgbEngine.cpp
    src/Bundle.cpp
    src/Fans.cpp
    src/Elevate.cpp
    src/Tweaks.cpp
    src/Bass.cpp
    src/Holo.cpp
    src/HoloShader.cpp
    src/HoloCompute.cpp
    src/Quiet.cpp
    src/Zoom.cpp
    src/Meter.cpp
    src/Fps.cpp
    src/RustGfx.cpp
    src/app.rc)

target_compile_definitions(Rads PRIVATE UNICODE _UNICODE)
target_compile_options(Rads PRIVATE /utf-8)
target_link_libraries(Rads PRIVATE comctl32 comdlg32 shell32 advapi32 ole32 Magnification gdiplus dwmapi ws2_32 setupapi)
