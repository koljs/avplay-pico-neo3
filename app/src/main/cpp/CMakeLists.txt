cmake_minimum_required(VERSION 3.22.1)
project(avplayvr CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Khronos OpenXR loader (vendored under cpp/openxr, Apache-2.0).
# 只构建 loader，不构建 API layer / 测试 / 规范文档。
# ---------------------------------------------------------------------------
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_LOADER ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_SPECIFICATION OFF CACHE BOOL "" FORCE)
set(BUILD_FORCE_GENERATION OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_LOADER_TESTS OFF CACHE BOOL "" FORCE)
enable_testing()
add_subdirectory(openxr ${CMAKE_CURRENT_BINARY_DIR}/openxr-build)

add_library(avplayvr SHARED
    src/jni_bridge.cpp
    src/vr_app.cpp
    src/gl_scene.cpp
    src/xr_backend.cpp
)

target_include_directories(avplayvr PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/openxr/include
)

target_compile_options(avplayvr PRIVATE -Wall -Wno-unused-parameter)

find_library(ANDROID_LIB android)
find_library(LOG_LIB log)
find_library(GLES_LIB GLESv3)
find_library(EGL_LIB EGL)
find_library(JNIGRAPHICS_LIB jnigraphics)

target_link_libraries(avplayvr
    openxr_loader
    ${ANDROID_LIB}
    ${LOG_LIB}
    ${GLES_LIB}
    ${EGL_LIB}
    ${JNIGRAPHICS_LIB}
)
