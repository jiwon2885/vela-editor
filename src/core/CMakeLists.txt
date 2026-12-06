# vela_core: platform-independent edit model (no Qt, no FFmpeg).
add_library(vela_core STATIC
    src/Time.cpp
    src/Model.cpp
    src/Timeline.cpp
    src/ProjectIO.cpp
)
target_include_directories(vela_core PUBLIC include)
target_link_libraries(vela_core PUBLIC nlohmann_json::nlohmann_json)
