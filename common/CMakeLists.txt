cmake_minimum_required(VERSION 3.20)
project(common LANGUAGES CXX)

add_library(common INTERFACE)

target_include_directories(common
	INTERFACE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(common INTERFACE simulator::logging_core nlohmann_json::nlohmann_json)

# SettingsStore has a compiled implementation, so it ships as its own small
# static target beside the header-only `common` INTERFACE library. It uses the
# same include directories, so `#include "settings_store.h"` resolves like the
# other common headers.
add_library(settings_store STATIC
	src/settings_store.cpp
)
target_include_directories(settings_store
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(settings_store PUBLIC simulator::logging_core)
add_library(simulator::settings_store ALIAS settings_store)