cmake_minimum_required(VERSION 3.25)

project(Vela VERSION 0.1.3 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(VELA_BUILD_APP   "Build the Qt desktop application" ON)
option(VELA_BUILD_TESTS "Build automated tests" ON)
option(VELA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(VELA_BUILD_EXAMPLE_PLUGINS "Build the example video effect plug-ins (examples/plugins; used by tests)" ON)

if(MSVC)
    add_compile_options(/utf-8 /W4 /MP "$<$<COMPILE_LANGUAGE:CXX>:/permissive-;/Zc:__cplusplus>")
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(VELA_WARNINGS_AS_ERRORS)
        add_compile_options(/WX)
    endif()
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    if(VELA_WARNINGS_AS_ERRORS)
        add_compile_options(-Werror)
    endif()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(FFMPEG REQUIRED)  # vcpkg-provided FindFFMPEG wrapper (LGPL build, see LICENSES.md)

add_subdirectory(src/core)
add_subdirectory(src/interchange)
add_subdirectory(src/media)
add_subdirectory(src/ai)
add_subdirectory(src/qtext)
add_subdirectory(src/cli)

if(VELA_BUILD_APP)
    add_subdirectory(src/app)
endif()

if(VELA_BUILD_EXAMPLE_PLUGINS)
    add_subdirectory(examples/plugins)
endif()

if(VELA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
