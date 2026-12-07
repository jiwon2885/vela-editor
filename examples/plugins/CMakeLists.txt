# Example video effect plug-ins (stable C ABI: src/media/include/vela/media/PluginApi.h,
# docs/plugins.md). They only need that header, not the Vela libraries.
#
# Output goes to <build>/example-plugins (not bin/plugins), so development builds and
# packages do not load them automatically; copy a library into a "plugins" folder next to
# the executable (or into the app data folder) to use it. Tests load it from here.
add_library(vela_plugin_invert SHARED invert/invert.c)
target_include_directories(vela_plugin_invert PRIVATE ${PROJECT_SOURCE_DIR}/src/media/include)
set_target_properties(vela_plugin_invert PROPERTIES
    PREFIX ""
    OUTPUT_NAME "invert"
    C_VISIBILITY_PRESET hidden
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/example-plugins$<0:>"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/example-plugins$<0:>"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/example-plugins/lib$<0:>"
)
