cmake_minimum_required(VERSION 3.15)

project(sonoroom-obs-source LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

option(SONOROOM_USE_OFFICIAL_OBS_HEADERS "Use installed OBS Studio headers instead of bundled ABI declarations" OFF)
set(OBS_HEADERS_DIR "" CACHE PATH "Directory containing obs-module.h and util/platform.h")

set(PLUGIN_SOURCES
    Source/sonoroom-obs-plugin.cpp
    Source/obs-abi.h
)

add_library(sonoroom_obs_source MODULE ${PLUGIN_SOURCES})

target_include_directories(sonoroom_obs_source PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Source"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Source"
)

if(SONOROOM_USE_OFFICIAL_OBS_HEADERS)
    if(NOT OBS_HEADERS_DIR)
        message(FATAL_ERROR "SONOROOM_USE_OFFICIAL_OBS_HEADERS requires OBS_HEADERS_DIR")
    endif()
    target_compile_definitions(sonoroom_obs_source PRIVATE SONOROOM_USE_OFFICIAL_OBS_HEADERS=1)
    target_include_directories(sonoroom_obs_source PRIVATE "${OBS_HEADERS_DIR}")
endif()

target_link_libraries(sonoroom_obs_source PRIVATE Threads::Threads)

set_target_properties(sonoroom_obs_source PROPERTIES
    OUTPUT_NAME "sonoroom-obs-source"
    PREFIX ""
)

if(WIN32)
    set(OBS_IMPORT_DEF "${CMAKE_CURRENT_SOURCE_DIR}/obs-import.def")
    set(OBS_IMPORT_LIB "${CMAKE_CURRENT_BINARY_DIR}/obs.lib")

    add_custom_command(
        OUTPUT "${OBS_IMPORT_LIB}"
        COMMAND "${CMAKE_AR}" /nologo /machine:x64 "/def:${OBS_IMPORT_DEF}" "/out:${OBS_IMPORT_LIB}"
        DEPENDS "${OBS_IMPORT_DEF}"
        COMMENT "Generating obs.lib import library"
        VERBATIM
    )
    add_custom_target(sonoroom_obs_import_lib DEPENDS "${OBS_IMPORT_LIB}")
    add_dependencies(sonoroom_obs_source sonoroom_obs_import_lib)
    target_link_libraries(sonoroom_obs_source PRIVATE "${OBS_IMPORT_LIB}")
elseif(APPLE)
    set_source_files_properties(
        data/locale/en-US.ini
        data/locale/zh-TW.ini
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/locale"
    )
    target_sources(sonoroom_obs_source PRIVATE
        data/locale/en-US.ini
        data/locale/zh-TW.ini
    )

    set_target_properties(sonoroom_obs_source PROPERTIES
        BUNDLE TRUE
        BUNDLE_EXTENSION "plugin"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "sonoroom-obs-source"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.sonoroom.obs-source"
        MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
        MACOSX_BUNDLE_COPYRIGHT "Copyright (c) SonoRoom"
    )

    # Resolve libobs symbols at OBS load time; no OBS.app is needed to link.
    target_link_options(sonoroom_obs_source PRIVATE "-Wl,-undefined,dynamic_lookup")
endif()
