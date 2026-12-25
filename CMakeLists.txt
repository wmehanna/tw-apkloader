cmake_minimum_required(VERSION 3.22.1)
project(twapkloader LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

set(SRC_DIR ${CMAKE_CURRENT_LIST_DIR}/src)

add_library(twapkloader SHARED
    ${SRC_DIR}/loader/macho_loader.c
    ${SRC_DIR}/loader/dyld_fixups.c
    ${SRC_DIR}/loader/variadic_trampolines.S
    ${SRC_DIR}/loader/variadic_wrappers.c
    ${SRC_DIR}/loader/unwind_bridge.cpp
    ${SRC_DIR}/loader/symbol_resolver.cpp
    ${SRC_DIR}/libc_wrapper/errno_wrapper.c
    ${SRC_DIR}/libc_wrapper/network.c
    ${SRC_DIR}/libc_wrapper/open_wrapper.c
    ${SRC_DIR}/libc_wrapper/register.c
    ${SRC_DIR}/runtime/objc_msgSend_arm64.S
    ${SRC_DIR}/runtime/objc_runtime.cpp
    ${SRC_DIR}/runtime/ui_bridges.cpp
    ${SRC_DIR}/runtime/ns_bridges.cpp
    ${SRC_DIR}/runtime/framework_stubs.cpp
    ${SRC_DIR}/runtime/runtime_init.cpp
    ${SRC_DIR}/runtime/touch_classes.cpp
    ${SRC_DIR}/port/tw_bridges.cpp
    ${SRC_DIR}/port/tw_foundation.cpp
    ${SRC_DIR}/port/tw_selftest.cpp
    ${SRC_DIR}/port/tw_gl.cpp
    ${SRC_DIR}/port/tw_ui.cpp
    ${SRC_DIR}/port/tw_audio.cpp
    ${SRC_DIR}/port/tw_main.cpp
    ${SRC_DIR}/port/tw_jni.cpp
)

target_include_directories(twapkloader PRIVATE
    ${SRC_DIR}/loader
    ${SRC_DIR}/libc_wrapper
    ${SRC_DIR}/runtime
    ${SRC_DIR}/port
)

target_compile_options(twapkloader PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
    -pthread
)

target_link_options(twapkloader PRIVATE
    "-pthread"
    "-Wl,-z,max-page-size=16384"
)

target_link_libraries(twapkloader PRIVATE
    GLESv1_CM
    EGL
    aaudio
    mediandk
    android
    jnigraphics
    log
    dl
    m
    z
    c++_static
)
