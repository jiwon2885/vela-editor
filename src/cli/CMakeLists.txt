add_executable(vela-cli main.cpp Bench.cpp Bench.h)
target_compile_definitions(vela-cli PRIVATE VELA_VERSION="${PROJECT_VERSION}")
target_link_libraries(vela-cli PRIVATE vela_media vela_qtext vela_interchange vela_ai)
