if(NOT DEFINED VERSION_FILE)
    message(FATAL_ERROR "VERSION_FILE is not defined")
endif()

if(NOT EXISTS "${VERSION_FILE}")
    message(FATAL_ERROR "VERSION file not found: ${VERSION_FILE}")
endif()

file(STRINGS "${VERSION_FILE}" _lines LIMIT_COUNT 1)
list(LENGTH _lines _len)
if(_len EQUAL 0)
    message(FATAL_ERROR "VERSION file is empty: ${VERSION_FILE}")
endif()

list(GET _lines 0 _current)
string(STRIP "${_current}" _current)

if(NOT _current MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
    message(FATAL_ERROR "Invalid semantic version in ${VERSION_FILE}: '${_current}'")
endif()

set(_major "${CMAKE_MATCH_1}")
set(_minor "${CMAKE_MATCH_2}")
set(_patch "${CMAKE_MATCH_3}")
math(EXPR _next_patch "${_patch} + 1")
set(_next "${_major}.${_minor}.${_next_patch}")

file(WRITE "${VERSION_FILE}" "${_next}\n")
message(STATUS "[AutoBump] Version incremented: ${_current} -> ${_next}")
