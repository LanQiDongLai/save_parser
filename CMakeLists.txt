cmake_minimum_required(VERSION 3.16)

project(mcvc VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(ZLIB REQUIRED)

qt_standard_project_setup()

qt_add_executable(${PROJECT_NAME}
    src/main.cpp
    src/world/RegionWorld.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE Qt6::Widgets ZLIB::ZLIB)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

set_target_properties(${PROJECT_NAME} PROPERTIES
    WIN32_EXECUTABLE ON
    MACOSX_BUNDLE ON
)

include(CTest)
if(BUILD_TESTING)
    add_executable(region_world_test
        tests/RegionWorldTest.cpp
        src/world/RegionWorld.cpp
    )
    target_link_libraries(region_world_test PRIVATE ZLIB::ZLIB)
    target_include_directories(region_world_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME region_world_test COMMAND region_world_test)
endif()
