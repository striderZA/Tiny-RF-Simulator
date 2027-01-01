cmake_minimum_required(VERSION 3.20)
project(mismatch_analysis LANGUAGES CXX)

add_library(mismatch_analysis STATIC src/mismatch_analysis.cpp)
add_library(simulator::mismatch_analysis ALIAS mismatch_analysis)

target_include_directories(mismatch_analysis PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(mismatch_analysis
    PUBLIC simulator::touchstone_parser
    PRIVATE nlohmann_json::nlohmann_json
)
set_target_properties(mismatch_analysis PROPERTIES FOLDER "Library")
