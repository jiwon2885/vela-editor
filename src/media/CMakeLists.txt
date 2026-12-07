# vela_media: FFmpeg-based decode / render / encode (no Qt).
add_library(vela_media STATIC
    src/Media.cpp
    src/Render.cpp
    src/Export.cpp
    src/TestMedia.cpp
    src/Effects.cpp
    src/AudioEffects.cpp
    src/Proxy.cpp
    src/Bench.cpp
    src/Scale.cpp
    src/HdrTone.cpp
    src/Parallel.cpp
    src/Stabilize.cpp
    src/Plugins.cpp
    src/Sync.cpp
    src/TimeStretch.cpp
    src/TransportAudio.cpp
)
target_include_directories(vela_media PUBLIC include ${FFMPEG_INCLUDE_DIRS})
target_link_directories(vela_media PUBLIC ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(vela_media PUBLIC vela_core ${FFMPEG_LIBRARIES})
if(NOT WIN32)
    target_link_libraries(vela_media PUBLIC ${CMAKE_DL_LIBS})  # dlopen for plug-ins
endif()
if(APPLE)
    target_link_libraries(vela_media PUBLIC "-framework VideoToolbox" "-framework CoreMedia"
        "-framework CoreVideo" "-framework CoreFoundation" "-framework AudioToolbox")
endif()
