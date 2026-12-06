find_package(Catch2 3 CONFIG REQUIRED)
include(Catch)

add_executable(vela_core_tests test_time.cpp test_timeline.cpp test_projectio.cpp)
target_link_libraries(vela_core_tests PRIVATE vela_core Catch2::Catch2WithMain)
catch_discover_tests(vela_core_tests TEST_PREFIX "core:" DISCOVERY_MODE PRE_TEST)

add_executable(vela_media_tests test_media.cpp test_effects.cpp)
target_link_libraries(vela_media_tests PRIVATE vela_media vela_qtext Catch2::Catch2WithMain)
catch_discover_tests(vela_media_tests TEST_PREFIX "media:" DISCOVERY_MODE PRE_TEST
    PROPERTIES TIMEOUT 300)
