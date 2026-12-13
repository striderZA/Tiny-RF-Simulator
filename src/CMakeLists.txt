cmake_minimum_required(VERSION 3.20)

project(rf_simulator LANGUAGES CXX)

add_executable(tiny-rf-simulator
    main.cpp
)

if(WIN32)
    enable_language(RC)
    target_sources(tiny-rf-simulator PRIVATE spectrum_bars.rc)
    target_include_directories(tiny-rf-simulator PRIVATE ${CMAKE_SOURCE_DIR}/assets/icons)
    set_property(SOURCE spectrum_bars.rc APPEND PROPERTY OBJECT_DEPENDS
        "${CMAKE_SOURCE_DIR}/assets/icons/spectrum-bars.ico")
endif()

target_link_libraries(tiny-rf-simulator
    PRIVATE
        simulator::app     # app orchestrates everything
)

# Optional: organize inside IDE
set_target_properties(tiny-rf-simulator PROPERTIES FOLDER "Executable")
