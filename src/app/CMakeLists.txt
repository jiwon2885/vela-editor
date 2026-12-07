find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Multimedia Network)
qt_standard_project_setup()

# All UI code lives in a static library so GUI end-to-end tests can drive the real
# MainWindow; the executable only adds main().
add_library(vela_ui STATIC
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
    Icons.cpp Icons.h
    EffectsBrowser.cpp EffectsBrowser.h
    ScopesWidget.cpp ScopesWidget.h
    AudioMeter.cpp AudioMeter.h
    AiPanel.cpp AiPanel.h
    ModelManager.cpp ModelManager.h
    ProxyManager.cpp ProxyManager.h
    RenderQueue.cpp RenderQueue.h
    RenderQueuePanel.cpp RenderQueuePanel.h
    Shortcuts.cpp Shortcuts.h
    Workspaces.cpp Workspaces.h
    Presets.cpp Presets.h
    CurveEditor.cpp CurveEditor.h
    StabilizeJob.cpp StabilizeJob.h
    AngleViewer.cpp AngleViewer.h
    Motion.cpp Motion.h
)
set_target_properties(vela_ui PROPERTIES AUTOMOC ON)
target_include_directories(vela_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(vela_ui PUBLIC VELA_VERSION="${PROJECT_VERSION}")
# Qt Network (LGPL) is used only for user-initiated speech model downloads (ModelManager).
target_link_libraries(vela_ui PUBLIC vela_media vela_qtext vela_interchange vela_ai Qt6::Widgets Qt6::Multimedia Qt6::Network)
if(APPLE)
    # System "Reduce motion" setting (NSWorkspace); the .mm is compiled by the C++ compiler (clang).
    target_sources(vela_ui PRIVATE Motion_mac.mm)
    target_link_libraries(vela_ui PRIVATE "-framework AppKit" "-framework Foundation")
endif()

# The product is called "Chan" (the code keeps the Vela name internally).
set(CHAN_ICON_DIR "${CMAKE_SOURCE_DIR}/packaging/icons")
if(APPLE)
    set(CHAN_ICON_SRC "${CHAN_ICON_DIR}/Chan.icns")
    set_source_files_properties(${CHAN_ICON_SRC} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
elseif(WIN32)
    set(CHAN_ICON_SRC "${CHAN_ICON_DIR}/chan.rc")  # executable icon (Explorer, taskbar)
endif()
qt_add_executable(Vela WIN32 MACOSX_BUNDLE main.cpp ${CHAN_ICON_SRC})
target_link_libraries(Vela PRIVATE vela_ui)
qt_add_resources(Vela "appicon" PREFIX "/" BASE "${CHAN_ICON_DIR}" FILES "${CHAN_ICON_DIR}/chan-256.png")

set_target_properties(Vela PROPERTIES
    OUTPUT_NAME "Chan"
    MACOSX_BUNDLE_GUI_IDENTIFIER "app.chan.editor"
    MACOSX_BUNDLE_BUNDLE_NAME "Chan"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in"
)
