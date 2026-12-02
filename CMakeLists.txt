cmake_minimum_required(VERSION 3.20)
project(LegacyMemMgr LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(LegacyMemMgr WIN32
    src/main_wnd.cpp
    src/nt_engine.cpp
    src/ui_graphs.cpp
    src/alert_banner.cpp
    src/app.rc
)

target_include_directories(LegacyMemMgr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_compile_definitions(LegacyMemMgr PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    PSAPI_VERSION=2
)

if(MSVC)
    # Remove default /EHsc and /RTC flags so size/anti-freeze flags apply cleanly
    string(REGEX REPLACE "/EH[a-z]+" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REGEX REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REGEX REPLACE "/Ob[0-9]" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    string(REGEX REPLACE "/O[12x]" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")

    set_property(TARGET LegacyMemMgr PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

    target_compile_options(LegacyMemMgr PRIVATE
        /utf-8
        /W4
        $<$<CONFIG:Release>:/O1 /Os /GL /GS- /EHs-c- /GR- /Gw /Gy>
    )

    target_link_options(LegacyMemMgr PRIVATE
        /SUBSYSTEM:WINDOWS
        /STACK:262144,65536
        /MANIFEST:NO
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO>
    )
endif()

target_link_libraries(LegacyMemMgr PRIVATE
    kernel32
    user32
    gdi32
    comctl32
    advapi32
    shell32
)
