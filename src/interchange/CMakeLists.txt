# vela_interchange: FCPXML import/export (pugixml, MIT).
find_package(pugixml CONFIG REQUIRED)
add_library(vela_interchange STATIC src/Fcpxml.cpp src/Srt.cpp)
target_include_directories(vela_interchange PUBLIC include)
target_link_libraries(vela_interchange PUBLIC vela_core PRIVATE pugixml::pugixml)