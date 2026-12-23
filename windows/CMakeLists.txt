cmake_minimum_required(VERSION 3.22)
project(DandanWindows LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 静态链接 MSVC 运行时（/MT），目标机免装 VC++ Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
    add_compile_options(/utf-8 /W3 /EHsc /bigobj /permissive- /Zc:__cplusplus)
    add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

# 纯 C++20 核心库（零 Win32 依赖）
add_library(dandan_core STATIC src/core/core.cpp)
target_include_directories(dandan_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

enable_testing()
add_executable(dandan_core_tests tests/core_tests.cpp)
target_link_libraries(dandan_core_tests PRIVATE dandan_core)
add_test(NAME core_tests COMMAND dandan_core_tests)

# Windows 11 原生浮窗应用
add_library(dandan_native STATIC
    src/app/app_controller.cpp
    src/platform/services.cpp
    src/platform/capture.cpp
    src/ui/uikit.cpp
    src/ui/views.cpp
    src/ui/main_window.cpp
)
target_include_directories(dandan_native PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dandan_native PUBLIC
    dandan_core
    d2d1 dwrite dcomp dxgi dwmapi windowscodecs
    winhttp advapi32 user32 gdi32 ole32 oleaut32 uuid shlwapi shell32
    uiautomationcore oleacc comctl32 windowsapp runtimeobject shcore imm32
)
add_executable(Dandan WIN32 app.rc src/app/main.cpp)
target_link_libraries(Dandan PRIVATE dandan_native)
target_link_options(Dandan PRIVATE "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/app.manifest")

add_executable(native_tests tests/native_tests.cpp)
target_link_libraries(native_tests PRIVATE dandan_native)
add_test(NAME native_tests COMMAND native_tests)

# 交互桌面测试显式运行，不在无桌面的 CI 中抢占鼠标和键盘。
add_executable(desktop_tests EXCLUDE_FROM_ALL tests/desktop_tests.cpp)
target_link_libraries(desktop_tests PRIVATE dandan_native)
add_dependencies(desktop_tests Dandan)
