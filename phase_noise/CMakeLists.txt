cmake_minimum_required(VERSION 3.20)
project(phase_noise LANGUAGES CXX)

# ---- Phase-noise engine (UI-free) ----
add_library(phase_noise STATIC src/phase_noise.cpp src/phase_noise_mixing.cpp)
add_library(simulator::phase_noise ALIAS phase_noise)
target_include_directories(phase_noise PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(phase_noise PUBLIC common)
set_target_properties(phase_noise PROPERTIES FOLDER "Library")
