cmake_minimum_required(VERSION 3.16)

project(mcvc VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(ZLIB REQUIRED)

# Core version-control library (no Qt dependency).
add_library(mcvc_core STATIC
    src/core/region_io.cpp
    src/core/store.cpp
    src/core/wtree.cpp
    src/core/repo.cpp
)
target_link_libraries(mcvc_core PUBLIC ZLIB::ZLIB)
target_include_directories(mcvc_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Command-line interface.
add_executable(mcvc_cli src/cli/main.cpp)
set_target_properties(mcvc_cli PROPERTIES OUTPUT_NAME mcvc)
target_link_libraries(mcvc_cli PRIVATE mcvc_core)

# Optional Qt viewer/parser GUI.
find_package(Qt6 QUIET COMPONENTS Widgets)
if(Qt6_FOUND)
    qt_standard_project_setup()

    qt_add_executable(mcvc_gui
        src/main.cpp
        src/world/RegionWorld.cpp
    )
    target_link_libraries(mcvc_gui PRIVATE Qt6::Widgets ZLIB::ZLIB)
    target_include_directories(mcvc_gui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    set_target_properties(mcvc_gui PROPERTIES
        WIN32_EXECUTABLE ON
        MACOSX_BUNDLE ON
    )

    qt_add_executable(mcvc_map_viewer
        src/mapviewer/main.cpp
        src/mapviewer/MapViewerWidget.cpp
    )
    target_link_libraries(mcvc_map_viewer PRIVATE Qt6::Widgets mcvc_core)
    set_target_properties(mcvc_map_viewer PROPERTIES
        WIN32_EXECUTABLE ON
        MACOSX_BUNDLE ON
    )
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(region_world_test
        tests/RegionWorldTest.cpp
        src/world/RegionWorld.cpp
    )
    target_link_libraries(region_world_test PRIVATE ZLIB::ZLIB)
    target_include_directories(region_world_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME region_world_test COMMAND region_world_test)

    add_executable(mcvc_test tests/McvcTest.cpp)
    target_link_libraries(mcvc_test PRIVATE mcvc_core)
    add_test(NAME mcvc_test COMMAND mcvc_test)
endif()
