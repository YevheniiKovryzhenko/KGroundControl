# Decode the compressed event metadata supplied by PX4 itself.
if(DEFINED BUILD_SHARED_LIBS)
    set(_report_previous_shared "${BUILD_SHARED_LIBS}")
    set(_report_had_shared TRUE)
endif()
set(BUILD_SHARED_LIBS OFF)
set(XZ_NLS OFF CACHE BOOL "" FORCE)
set(XZ_TOOL_XZ OFF CACHE BOOL "" FORCE)
set(XZ_TOOL_XZDEC OFF CACHE BOOL "" FORCE)
set(XZ_TOOL_LZMADEC OFF CACHE BOOL "" FORCE)
set(XZ_TOOL_LZMAINFO OFF CACHE BOOL "" FORCE)
set(XZ_DOC OFF CACHE BOOL "" FORCE)
set(XZ_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(vehicle_xz
    GIT_REPOSITORY https://github.com/tukaani-project/xz.git
    GIT_TAG 87a90e3bb803a35289eaf98e1aa47844d7f57774
)
FetchContent_MakeAvailable(vehicle_xz)
FetchContent_Declare(vehicle_events
    GIT_REPOSITORY https://github.com/mavlink/libevents.git
    GIT_TAG 0ef305faa4cffdb09f01ca862ebfc108b7ff0cd5
    SOURCE_SUBDIR libs/cpp
)
FetchContent_MakeAvailable(vehicle_events)
if(_report_had_shared)
    set(BUILD_SHARED_LIBS "${_report_previous_shared}")
else()
    unset(BUILD_SHARED_LIBS)
endif()
unset(_report_previous_shared)
unset(_report_had_shared)
