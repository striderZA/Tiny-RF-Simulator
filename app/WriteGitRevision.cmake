# The target runs on every build; only a revision change rewrites the header.
execute_process(COMMAND git rev-parse --short HEAD
    OUTPUT_VARIABLE revision
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE status
)
if(NOT status STREQUAL "0")
    set(revision "")
endif()
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT "#pragma once\n#define APP_GIT_HASH \"@revision@\"\n" @ONLY)
