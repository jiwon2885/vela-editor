add_executable(vela-cli main.cpp)
target_link_libraries(vela-cli PRIVATE vela_media vela_qtext vela_interchange vela_ai)
