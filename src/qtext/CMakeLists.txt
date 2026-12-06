# vela_qtext: Qt-based text rendering for title clips (QtGui only, no widgets).
find_package(Qt6 6.5 REQUIRED COMPONENTS Gui)
add_library(vela_qtext STATIC TitleRenderer.cpp TitleRenderer.h)
target_include_directories(vela_qtext PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vela_qtext PUBLIC vela_media Qt6::Gui)
