cmake_minimum_required(VERSION 3.16)
project(ucad C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_executable(ucad
    src/main.c
    src/view.c
    src/jobs.c
    src/tune.c
    src/text.c
    src/shell.c
    src/hatch.c
    src/settings.c
    src/config.c
    src/osnapcard.c
    src/textcard.c
    src/linecard.c
    src/dimcard.c
    src/dxfio.c
    src/filecard.c
    src/scene.c
    src/dxf.c
    src/dxf_write.c
    src/selftest.c
    src/spirv.c
)

target_include_directories(ucad PRIVATE src)
find_package(Threads REQUIRED)
target_link_libraries(ucad PRIVATE Threads::Threads)

if(APPLE)
    enable_language(OBJC)
    target_sources(ucad PRIVATE src/platform_macos.m src/gpu_metal.m)
    set_source_files_properties(src/platform_macos.m src/gpu_metal.m PROPERTIES
        COMPILE_FLAGS "-fno-objc-arc")
    target_compile_definitions(ucad PRIVATE UCAD_HAS_METAL=1)
    target_link_libraries(ucad PRIVATE
        "-framework Cocoa"
        "-framework Metal"
        "-framework QuartzCore"
        "-framework CoreGraphics")
elseif(WIN32)
    target_sources(ucad PRIVATE src/platform_win32.c src/gpu_vulkan.c)
    target_compile_definitions(ucad PRIVATE
        UCAD_HAS_VULKAN=1
        VK_USE_PLATFORM_WIN32_KHR
        WIN32_LEAN_AND_MEAN
        NOMINMAX)
    target_link_libraries(ucad PRIVATE user32 gdi32)
else()
    target_sources(ucad PRIVATE src/platform_linux.c src/gpu_vulkan.c)
    find_package(X11 REQUIRED)
    target_compile_definitions(ucad PRIVATE UCAD_HAS_VULKAN=1 VK_USE_PLATFORM_XLIB_KHR)
    target_link_libraries(ucad PRIVATE X11::X11 ${CMAKE_DL_LIBS})
    find_library(UCAD_XI Xi)
    if(UCAD_XI)
        target_link_libraries(ucad PRIVATE ${UCAD_XI})
        target_compile_definitions(ucad PRIVATE UCAD_HAS_XI=1)
    endif()
endif()

if(NOT APPLE)
    find_path(VULKAN_INCLUDE_DIR vulkan/vulkan.h)
    if(NOT VULKAN_INCLUDE_DIR)
        message(FATAL_ERROR "vulkan/vulkan.h not found. Install the Vulkan headers.")
    endif()
    target_include_directories(ucad PRIVATE ${VULKAN_INCLUDE_DIR})
endif()

if(NOT WIN32)
    target_link_libraries(ucad PRIVATE m)
endif()

if(MSVC)
    target_compile_options(ucad PRIVATE /W4)
else()
    target_compile_options(ucad PRIVATE -Wall -Wextra -Wpedantic)
endif()
