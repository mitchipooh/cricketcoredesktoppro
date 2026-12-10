cmake_minimum_required(VERSION 3.24)
project(CricketCoreDesktopPro VERSION 0.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    add_compile_definitions(
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
    )
endif()

option(BUILD_CRICKET_SCORING_LIB "Build the C++ cricket scoring library (decoupled from Broadcast Studio)" OFF)
if(BUILD_CRICKET_SCORING_LIB)
    add_subdirectory(cricket)
endif()
add_subdirectory(engine)
add_subdirectory(app)
