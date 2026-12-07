add_executable(vela-cli main.cpp Bench.cpp Bench.h)
target_link_libraries(vela-cli PRIVATE vela_media vela_qtext vela_interchange vela_ai)
