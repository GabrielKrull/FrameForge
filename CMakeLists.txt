cmake_minimum_required(VERSION 3.20)
project(FrameForge VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Compiler warnings
if(MSVC)
    add_compile_options(/W4 /WX- /utf-8 /permissive-)
endif()

# === Shared core ===
# Everything except the entry point. Both executables link against this
# library, so the standalone preview build does not duplicate sources.
set(FRAMEFORGE_CORE_SOURCES
    src/diagnostics/Logger.cpp
    src/diagnostics/Metrics.cpp
    src/diagnostics/Telemetry.cpp
    src/capture/DeviceEnumerator.cpp
    src/capture/VideoCapturer.cpp
    src/capture/DeviceCaptureSession.cpp
    src/capture/CaptureRunner.cpp
    src/capture/VirtualCameraSupport.cpp
    src/virtual_camera/VirtualCameraSession.cpp
    src/preview/D3D11Renderer.cpp
    src/preview/PreviewWindow.cpp
    src/preview/PreviewController.cpp
    src/audio/AudioEnumerator.cpp
    src/audio/AudioCapturer.cpp
    src/audio/AudioMetrics.cpp
    src/audio/AVSyncTracker.cpp
    src/audio/AudioRenderer.cpp
)

add_library(frameforge_core STATIC ${FRAMEFORGE_CORE_SOURCES})
target_include_directories(frameforge_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(frameforge_core PUBLIC
    mf
    mfplat
    mfreadwrite
    mfuuid
    mfsensorgroup
    ole32
    propsys
    d3d11
    dxgi
    d3dcompiler
)

# === Main executable ===
add_executable(frameforge src/main.cpp)
target_link_libraries(frameforge PRIVATE frameforge_core)

# === Dear ImGui (vendored, MIT, pinned to v1.92.9b) ===
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
add_library(frameforge_imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(frameforge_imgui PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
target_link_libraries(frameforge_imgui PUBLIC d3d11 dxgi imm32)

# UI/configuration layer only ships in the independent preview executable.
add_library(frameforge_preview_ui STATIC
    src/preview/PreviewSettings.cpp
    src/preview/PreviewDashboard.cpp
)
target_include_directories(frameforge_preview_ui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(frameforge_preview_ui PUBLIC
    frameforge_core
    frameforge_imgui
    shell32
)

# === Standalone preview executable ===
# EXCLUDE_FROM_ALL keeps normal builds from relinking this binary while a
# preview session is open. Build it explicitly with:
#   cmake --build <dir> --target frameforge_preview
add_executable(frameforge_preview EXCLUDE_FROM_ALL src/preview_main.cpp)
set_target_properties(frameforge_preview PROPERTIES OUTPUT_NAME "FrameForgePreview")
target_link_libraries(frameforge_preview PRIVATE frameforge_preview_ui)

# Session-scoped phase-5 probe. It expects the official Microsoft sample
# VirtualCameraMediaSource COM class to be installed locally for development.
add_executable(frameforge_virtual_camera_probe EXCLUDE_FROM_ALL
    tools/virtual_camera_probe.cpp
)
target_link_libraries(frameforge_virtual_camera_probe PRIVATE
    mf
    mfplat
    mfreadwrite
    mfuuid
    mfsensorgroup
    ole32
)
# Isolated synthetic Media Foundation source used to verify the virtual-camera
# stream contract without a physical capture device. Installation/registration
# is deliberately a separate packaging step.
add_library(frameforge_vcam_source SHARED
    src/virtual_camera/SyntheticMediaSource.cpp
    src/virtual_camera/VirtualCameraSource.def
)
target_include_directories(frameforge_vcam_source PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(frameforge_vcam_source PRIVATE
    mf
    mfplat
    mfuuid
    ole32
)
set_target_properties(frameforge_vcam_source PROPERTIES
    OUTPUT_NAME "FrameForgeVirtualCameraSource"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
)

# === Tests ===
option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
