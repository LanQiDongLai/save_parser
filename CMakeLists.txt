cmake_minimum_required(VERSION 3.16)

project(save_parser VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(ZLIB REQUIRED)

# 存档解析库：.mca 读写（region_io）、NBT/方块解码（nbt.h）、高层查询（RegionWorld）。
add_library(save_parser STATIC
    src/core/region_io.cpp
    src/world/RegionWorld.cpp
)
target_include_directories(save_parser PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(save_parser PUBLIC ZLIB::ZLIB)

# 仅作为顶层项目时构建演示程序与测试。
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_executable(save_parser_demo src/main.cpp)
    target_link_libraries(save_parser_demo PRIVATE save_parser)

    include(CTest)
    if(BUILD_TESTING)
        add_executable(region_world_test
            tests/RegionWorldTest.cpp
            src/world/RegionWorld.cpp
        )
        target_link_libraries(region_world_test PRIVATE ZLIB::ZLIB)
        target_include_directories(region_world_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        add_test(NAME region_world_test COMMAND region_world_test)

        add_executable(parser_test tests/ParserTest.cpp)
        target_link_libraries(parser_test PRIVATE save_parser)
        add_test(NAME parser_test COMMAND parser_test)
    endif()
endif()
