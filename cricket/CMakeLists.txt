add_library(cc_cricket STATIC
    src/CricketEngine.cpp
    src/DlsCalculator.cpp
)

target_include_directories(cc_cricket PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
