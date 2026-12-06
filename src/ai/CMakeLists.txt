# vela_ai: on-device analysis and AI editing helpers (no Qt).
#   - silence, scene-cut, loudness and highlight analysis (plain DSP, always built)
#   - speech recognition through whisper.cpp (MIT), loaded only while a job runs
# Results are expressed as ordinary timeline edits (vela_core), so they are undoable.
add_library(vela_ai STATIC
    src/Audio.cpp
    src/Silence.cpp
    src/Scenes.cpp
    src/Loudness.cpp
    src/Highlights.cpp
    src/Transcribe.cpp
    src/Fillers.cpp
    src/Commands.cpp
)
target_include_directories(vela_ai PUBLIC include)
target_link_libraries(vela_ai PUBLIC vela_media vela_interchange vela_core)

# libebur128 (MIT): EBU R128 / ITU-R BS.1770 loudness. vcpkg installs no CMake config.
find_path(EBUR128_INCLUDE_DIR ebur128.h REQUIRED)
find_library(EBUR128_LIBRARY NAMES ebur128 REQUIRED)
target_include_directories(vela_ai PRIVATE ${EBUR128_INCLUDE_DIR})
target_link_libraries(vela_ai PRIVATE ${EBUR128_LIBRARY})

# whisper.cpp (MIT) + ggml (MIT). Optional at build time so the editor can still be built
# without it; vcpkg.json always provides it (Metal backend on macOS, CPU elsewhere).
find_package(whisper CONFIG QUIET)
if(TARGET whisper)
    target_link_libraries(vela_ai PRIVATE whisper)
    target_compile_definitions(vela_ai PRIVATE VELA_HAVE_WHISPER=1)
    message(STATUS "vela_ai: whisper.cpp ${WHISPER_VERSION} enabled")
else()
    message(WARNING "vela_ai: whisper.cpp not found; speech recognition is disabled")
endif()
