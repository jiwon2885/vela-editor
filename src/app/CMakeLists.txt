find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Multimedia)
qt_standard_project_setup()

qt_add_executable(Vela WIN32 MACOSX_BUNDLE
    main.cpp
    MainWindow.cpp MainWindow.h
    Document.cpp Document.h
    Playback.cpp Playback.h
    ViewerWidget.cpp ViewerWidget.h
    TimelineWidget.cpp TimelineWidget.h
    MediaBrowser.cpp MediaBrowser.h
    Inspector.cpp Inspector.h
    ExportDialog.cpp ExportDialog.h
    Theme.cpp Theme.h
    MediaCache.cpp MediaCache.h
)
target_compile_definitions(Vela PRIVATE VELA_VERSION="${PROJECT_VERSION}")
target_link_libraries(Vela PRIVATE vela_media vela_qtext Qt6::Widgets Qt6::Multimedia)

set_target_properties(Vela PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER "app.vela.editor"
    MACOSX_BUNDLE_BUNDLE_NAME "Vela"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in"
)
