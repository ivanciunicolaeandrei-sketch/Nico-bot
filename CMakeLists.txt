cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
project(NicoBot VERSION 1.2.0)
add_library(${PROJECT_NAME} SHARED main.cpp)
if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "GEODE_SDK is not set")
endif()
add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)
setup_geode_mod(${PROJECT_NAME})

if (WIN32)
    include(FetchContent)
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(nico_zlib
        GIT_REPOSITORY https://github.com/madler/zlib.git
        GIT_TAG v1.3.1
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(nico_zlib)
    target_link_libraries(${PROJECT_NAME} zlibstatic)
    target_include_directories(${PROJECT_NAME} PRIVATE ${nico_zlib_SOURCE_DIR} ${nico_zlib_BINARY_DIR})
else()
    find_package(ZLIB REQUIRED)
    target_link_libraries(${PROJECT_NAME} ZLIB::ZLIB)
endif()
