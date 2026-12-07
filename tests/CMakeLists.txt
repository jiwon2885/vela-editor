find_package(Catch2 3 CONFIG REQUIRED)
include(Catch)

add_executable(vela_core_tests test_time.cpp test_timeline.cpp test_projectio.cpp test_fcpxml.cpp test_srt.cpp)
target_link_libraries(vela_core_tests PRIVATE vela_core vela_interchange Catch2::Catch2WithMain)
catch_discover_tests(vela_core_tests TEST_PREFIX "core:" DISCOVERY_MODE PRE_TEST)

add_executable(vela_media_tests test_media.cpp test_effects.cpp test_audiofx.cpp test_stabilize.cpp test_plugins.cpp
    test_titleanim.cpp test_multicam.cpp test_timestretch.cpp test_hdr.cpp)
target_link_libraries(vela_media_tests PRIVATE vela_media vela_qtext Catch2::Catch2WithMain)
# test_hdr.cpp checks an internal header of vela_media (HdrTone.h).
target_include_directories(vela_media_tests PRIVATE ${CMAKE_SOURCE_DIR}/src/media/src)
if(TARGET vela_plugin_invert)
    # The example plug-in is loaded at run time (not linked): tests find it here.
    add_dependencies(vela_media_tests vela_plugin_invert)
    target_compile_definitions(vela_media_tests PRIVATE VELA_EXAMPLE_PLUGIN="$<TARGET_FILE:vela_plugin_invert>")
endif()
catch_discover_tests(vela_media_tests TEST_PREFIX "media:" DISCOVERY_MODE PRE_TEST
    PROPERTIES TIMEOUT 300)

add_executable(vela_ai_tests test_ai.cpp)
target_link_libraries(vela_ai_tests PRIVATE vela_ai vela_media Catch2::Catch2WithMain)
catch_discover_tests(vela_ai_tests TEST_PREFIX "ai:" DISCOVERY_MODE PRE_TEST
    PROPERTIES TIMEOUT 300)

if(VELA_BUILD_APP)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(vela_gui_tests test_gui.cpp test_motion.cpp)
    target_link_libraries(vela_gui_tests PRIVATE vela_ui Qt6::Test Catch2::Catch2)
    if(TARGET vela_plugin_invert)
        add_dependencies(vela_gui_tests vela_plugin_invert)
        target_compile_definitions(vela_gui_tests PRIVATE VELA_EXAMPLE_PLUGIN="$<TARGET_FILE:vela_plugin_invert>")
    endif()
    catch_discover_tests(vela_gui_tests TEST_PREFIX "gui:" DISCOVERY_MODE PRE_TEST
        PROPERTIES TIMEOUT 300 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()