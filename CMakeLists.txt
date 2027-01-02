# To get started on a new plugin, copy this entire folder (containing this file and C++ sources) to
# a convenient location, and then start making modifications.

# The first line of any CMake project should be a call to `cmake_minimum_required`, which checks
# that the installed CMake will be able to understand the following CMakeLists, and ensures that
# CMake's behaviour is compatible with the named version. This is a standard CMake command, so more
# information can be found in the CMake docs.

cmake_minimum_required(VERSION 3.22)


if (WIN32)
    #set (CMAKE_GENERATOR_TOOLSET ClangCL)
    #static linking in Windows
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Target macOS 10.15+ (required for std::filesystem and modern SDK features)
option(UniversalBinary "Build universal binary for mac" ON)

if (APPLE)
    set (CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE INTERNAL "")
    if (UniversalBinary)
        set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE INTERNAL "")
        #set(CMAKE_OSX_ARCHITECTURES arm64 x86_64)
    endif()
endif()







# The top-level CMakeLists.txt file for a project must contain a literal, direct call to the
# `project()` command. `project()` sets up some helpful variables that describe source/binary
# directories, and the current project version. This is a standard CMake command.

project(SonoBus VERSION 2.0.0)

set(BUILDVERSION 81)

# Opus 1.6.1 source build (DRED + Deep PLC). Pinned archive with SHA-256 so
# macOS, Windows and Linux all compile the same modern codec. For offline
# builds, pass -DFETCHCONTENT_SOURCE_DIR_OPUS=/path/to/opus-1.6.1.
include(FetchContent)
set(OPUS_DRED ON CACHE BOOL "Enable Opus DRED and Deep PLC" FORCE)
set(OPUS_OSCE OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
# Match CMAKE_MSVC_RUNTIME_LIBRARY (/MT, /MTd) so Opus does not trigger
# LNK2038 runtime-library mismatch errors when linking the Windows executable.
set(OPUS_STATIC_RUNTIME ON CACHE BOOL "Build Opus with the static MSVC runtime" FORCE)
if(APPLE)
    # Opus only presumes NEON for CMAKE_SYSTEM_PROCESSOR=aarch64, while macOS
    # reports arm64. Force the presumption so ARM slices use NEON intrinsics
    # instead of falling back to scalar C code.
    set(OPUS_MAY_HAVE_NEON ON CACHE BOOL "" FORCE)
    if(CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(OPUS_PRESUME_NEON ON CACHE BOOL "" FORCE)
    endif()
endif()
FetchContent_Declare(opus
    URL https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz
    URL_HASH SHA256=6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(_sonoroom_opus_universal FALSE)
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    list(LENGTH CMAKE_OSX_ARCHITECTURES _sonoroom_osx_arch_count)
    if(_sonoroom_osx_arch_count GREATER 1)
        set(_sonoroom_opus_universal TRUE)
    endif()
endif()
if(_sonoroom_opus_universal)
    # Opus selects SSE/AVX2 vs NEON sources from CMAKE_SYSTEM_PROCESSOR and
    # cannot enable both in one multi-arch build. Build one static libopus.a
    # per architecture so every slice keeps its native SIMD, then lipo them.
    if(POLICY CMP0169)
        cmake_policy(PUSH)
        cmake_policy(SET CMP0169 OLD)
        FetchContent_Populate(opus)
        cmake_policy(POP)
    else()
        FetchContent_Populate(opus)
    endif()
    include(ExternalProject)
    find_program(SONOROOM_LIPO NAMES lipo)
    if(NOT SONOROOM_LIPO)
        message(FATAL_ERROR "Universal Opus build requires lipo")
    endif()
    set(_opus_universal_root "${CMAKE_BINARY_DIR}/opus-universal")
    set(_opus_universal_stamp_dir "${_opus_universal_root}/stamps")
    set(_opus_universal_lib "${_opus_universal_root}/libopus.a")
    set(_opus_arch_libs)
    set(_opus_build_stamps)
    set(_opus_arch_targets)
    foreach(_arch IN LISTS CMAKE_OSX_ARCHITECTURES)
        set(_opus_arch_name "sonoroom_opus_${_arch}")
        set(_opus_arch_dir "${_opus_universal_root}/${_arch}")
        set(_opus_arch_lib "${_opus_arch_dir}/libopus.a")
        set(_opus_preset_neon OFF)
        if(_arch MATCHES "arm64|aarch64")
            set(_opus_preset_neon ON)
        endif()
        list(APPEND _opus_arch_libs "${_opus_arch_lib}")
        list(APPEND _opus_build_stamps "${_opus_universal_stamp_dir}/${_opus_arch_name}-build")
        set(_opus_cmake_args
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
            -DCMAKE_SYSTEM_NAME=Darwin
            -DCMAKE_SYSTEM_PROCESSOR=${_arch}
            -DCMAKE_OSX_ARCHITECTURES=${_arch}
            -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
            -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY=${_opus_arch_dir}
            -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY_DEBUG=${_opus_arch_dir}
            -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE=${_opus_arch_dir}
            -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELWITHDEBINFO=${_opus_arch_dir}
            -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY_MINSIZEREL=${_opus_arch_dir}
            -DOPUS_DRED=ON
            -DOPUS_OSCE=OFF
            -DOPUS_BUILD_SHARED_LIBRARY=OFF
            -DOPUS_BUILD_TESTING=OFF
            -DOPUS_BUILD_PROGRAMS=OFF
            -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF
            -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF
            -DOPUS_STATIC_RUNTIME=ON
            -DOPUS_PRESUME_NEON=${_opus_preset_neon}
        )
        if(CMAKE_C_COMPILER_LAUNCHER)
            list(APPEND _opus_cmake_args -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER})
        endif()
        if(CMAKE_MAKE_PROGRAM)
            list(APPEND _opus_cmake_args -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM})
        endif()
        ExternalProject_Add(${_opus_arch_name}
            SOURCE_DIR "${opus_SOURCE_DIR}"
            BINARY_DIR "${_opus_arch_dir}"
            STAMP_DIR "${_opus_universal_stamp_dir}"
            CMAKE_GENERATOR "${CMAKE_GENERATOR}"
            DOWNLOAD_COMMAND ""
            UPDATE_COMMAND ""
            PATCH_COMMAND ""
            BUILD_BYPRODUCTS "${_opus_arch_lib}"
            INSTALL_COMMAND ""
            CMAKE_ARGS ${_opus_cmake_args}
        )
        list(APPEND _opus_arch_targets ${_opus_arch_name})
    endforeach()
    add_custom_command(
        OUTPUT "${_opus_universal_lib}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_opus_universal_root}"
        COMMAND "${SONOROOM_LIPO}" -create ${_opus_arch_libs} -output "${_opus_universal_lib}"
        DEPENDS ${_opus_build_stamps}
        COMMENT "Creating universal libopus.a (${CMAKE_OSX_ARCHITECTURES})"
        VERBATIM
    )
    add_custom_target(opus_universal DEPENDS "${_opus_universal_lib}")
    add_dependencies(opus_universal ${_opus_arch_targets})
    add_library(opus INTERFACE)
    target_link_libraries(opus INTERFACE "${_opus_universal_lib}")
    target_include_directories(opus INTERFACE "${opus_SOURCE_DIR}/include")
    add_dependencies(opus opus_universal)
else()
    FetchContent_MakeAvailable(opus)
endif()


# If you've installed JUCE somehow (via a package manager, or directly using the CMake install
# target), you'll need to tell this project that it depends on the installed copy of JUCE. If you've
# included JUCE directly in your source tree (perhaps as a submodule), you'll need to tell CMake to
# include that subdirectory as part of the build.

# find_package(JUCE CONFIG REQUIRED)        # If you've installed JUCE to your system
# or


# By default we don't want Xcode schemes to be made for modules, etc
set(CMAKE_XCODE_GENERATE_SCHEME OFF)

# No ZERO_CHECK target (it helps bust cache for cmake)
set(CMAKE_SUPPRESS_REGENERATION true)

# prevent install all
#set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY true)

# Adds all the module sources so they appear correctly in the IDE
# Must be set before JUCE is added as a sub-dir (or any targets are made)
# https://github.com/juce-framework/JUCE/commit/6b1b4cf7f6b1008db44411f2c8887d71a3348889
set_property(GLOBAL PROPERTY USE_FOLDERS YES)

# This is a failed attempt to bury ALL_BUILD in Targets/
# This should be called before any target is made
# Bug in Xcode? https://gitlab.kitware.com/cmake/cmake/-/issues/21383
set_property(GLOBAL PROPERTY PREDEFINED_TARGETS_FOLDER "Targets")

# Create a /Modules directory in the IDE with the JUCE Module code
option(JUCE_ENABLE_MODULE_SOURCE_GROUPS "Show all module sources in IDE projects" ON)


# include JUCE

add_subdirectory(deps/juce EXCLUDE_FROM_ALL )


juce_add_modules(deps/ff_meters)



# SonoRoom is a Standalone desktop application (DAW plugin export formats are dropped;
# VST3/AU/LV2 plugin *hosting* remains enabled for Shared Reverb and Mixer Inserts).
set (FormatsToBuild Standalone)


set (MacPList "<plist version=\"1.0\">
<dict>
<key>CFBundleVersion</key>
<string>${BUILDVERSION}</string>
<key>CFBundleURLTypes</key>
<array>
     <dict>
         <key>CFBundleURLName</key>
         <string>com.arwai.sonoroom</string>
         <key>CFBundleURLSchemes</key>
         <array>
              <string>sonoroom</string>
         </array>
      </dict>
     <dict>
         <key>CFBundleURLName</key>
         <string>net.sonobus</string>
         <key>CFBundleURLSchemes</key>
         <array>
              <string>sonobus</string>
         </array>
      </dict>
   </array>
</dict>
</plist>")


# `juce_add_plugin` adds a static library target with the name passed as the first argument
# (AudioPluginExample here). This target is a normal CMake target, but has a lot of extra properties set
# up by default. As well as this shared code static library, this function adds targets for each of
# the formats specified by the FORMATS arguments. This function accepts many optional arguments.
# Check the readme at `docs/CMake API.md` in the JUCE repo for the full list.

function(sono_add_custom_plugin_target target_name product_name formats is_instrument plugincode)

   if (is_instrument)
        set (vst3cats Instrument Network)
        set (bundle_id "com.Sonosaurus.SonoBus")
    else()
        set (vst3cats Fx Network)
        set (bundle_id "com.arwai.sonoroom")
   endif()

    juce_add_plugin("${target_name}"
        IS_SYNTH "${is_instrument}"
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COMPANY_NAME "Sonosaurus"
        BUNDLE_ID "${bundle_id}"
        MICROPHONE_PERMISSION_ENABLED TRUE

        ICON_BIG "images/sonobus_icon_mac_1024.png"
        ICON_SMALL "images/sonobus_icon_mac_256.png"
        NEEDS_WEB_BROWSER FALSE
        VST3_CATEGORIES "${vst3cats}"

	LV2URI "https://sonobus.net/lv2/sonobus"

        # mac settings
        HARDENED_RUNTIME_ENABLED TRUE
        HARDENED_RUNTIME_OPTIONS "com.apple.security.device.audio-input"
        PLIST_TO_MERGE "${MacPList}"
        AU_MAIN_TYPE "kAudioUnitType_MusicEffect"


        # other settings...
        PLUGIN_MANUFACTURER_CODE Sono
        PLUGIN_CODE ${plugincode}
        FORMATS ${formats}
        DESCRIPTION "${product_name} - Network Audio"
        PRODUCT_NAME "${product_name}")

    juce_generate_juce_header("${target_name}")


    set (HEADER_INCLUDES
        deps/aoo/lib
        deps/aoo/deps
    )

    set (PLAT_COMPILE_DEFS
        $<$<CONFIG:Debug>:LOGLEVEL=2>
        USE_CODEC_OPUS=1
        AOO_TIMEFILTER_CHECK=0
        AOO_STATIC)

    set(PlatSourceFiles
        Source/CrossPlatformUtils.h
      )


    # platform specific stuff
    if (APPLE)
        list (APPEND PlatSourceFiles  Source/CrossPlatformUtilsMac.mm)
    elseif (WIN32)
        set(ASIO_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../asiosdk" CACHE PATH "Path to the Steinberg ASIO SDK")
        if (NOT EXISTS "${ASIO_SDK_DIR}/common/iasiodrv.h")
            message(FATAL_ERROR "Set ASIO_SDK_DIR to the extracted Steinberg ASIO SDK directory.")
        endif()
        list (APPEND HEADER_INCLUDES "${ASIO_SDK_DIR}/common")
        list (APPEND PlatSourceFiles  Source/CrossPlatformUtilsWindows.cpp)

	message (STATUS "Win generator platform is: ${CMAKE_VS_PLATFORM_NAME}" )
        list (APPEND PLAT_COMPILE_DEFS
            _USE_MATH_DEFINES
            WINVER=0x0601
            _WIN32_WINNT=0x0601)
    else()
        # Linux
        list (APPEND PlatSourceFiles  Source/CrossPlatformUtilsLinux.cpp)
	list ( APPEND PLAT_COMPILE_DEFS
		JUCE_USE_MP3AUDIOFORMAT=1 )
    endif()



    set(SourceFiles
        ${PlatSourceFiles}
        Source/AutoUpdater.cpp
        Source/AutoUpdater.h
        Source/ChannelGroup.cpp
        Source/ChannelGroup.h
        Source/DebugLogC.h
        Source/EffectParams.cpp
        Source/EffectParams.h
        Source/GenericItemChooser.cpp
        Source/GenericItemChooser.h
        Source/LevelMeterLookAndFeelMethods.h
        Source/Metronome.cpp
        Source/Metronome.h
        Source/RoomLobbyView.cpp
        Source/RoomLobbyView.h
        Source/RunCumulantor.cpp
        Source/RunCumulantor.h
        Source/SonoDrawableButton.cpp
        Source/SonoDrawableButton.h
        Source/SonoLookAndFeel.cpp
        Source/SonoLookAndFeel.h
        Source/SonoStandaloneFilterApp.cpp
        Source/SonoStandaloneFilterWindow.h
        Source/SonoTextButton.cpp
        Source/SonoTextButton.h
        Source/RoomMixerControls.cpp
        Source/RoomMixerInsertRack.cpp
        Source/RoomMixerView.cpp
        Source/SonoRoomEditor.cpp
        Source/SonobusPluginEditor.cpp
        Source/SonobusPluginEditor.h
        Source/SonobusPluginProcessor.cpp
        Source/SonobusPluginProcessor.h
        Source/SonobusPluginProcessorInternal.h
        Source/SonobusPluginProcessorAudio.cpp
        Source/SonobusPluginProcessorMedia.cpp
        Source/SonobusPluginProcessorNetwork.cpp
        Source/SonobusPluginProcessorOscChat.cpp
        Source/SonobusPluginProcessorPeerControls.cpp
        Source/SonobusPluginProcessorPeers.cpp
        Source/SonobusPluginProcessorState.cpp
        Source/SonobusTypes.h
        Source/VersionInfo.cpp
        Source/VersionInfo.h
    )
    set(AOOSourceFiles
        deps/aoo/lib/src/SLIP.hpp
        deps/aoo/lib/src/client.cpp
        deps/aoo/lib/src/client.hpp
        deps/aoo/lib/src/codec_opus.cpp
        deps/aoo/lib/src/codec_pcm.cpp
        deps/aoo/lib/src/common.cpp
        deps/aoo/lib/src/common.hpp
        deps/aoo/lib/src/lockfree.hpp
        deps/aoo/lib/src/net_utils.cpp
        deps/aoo/lib/src/net_utils.hpp
        deps/aoo/lib/src/server.cpp
        deps/aoo/lib/src/server.hpp
        deps/aoo/lib/src/sink.cpp
        deps/aoo/lib/src/sink.hpp
        deps/aoo/lib/src/source.cpp
        deps/aoo/lib/src/source.hpp
        deps/aoo/lib/src/sync.cpp
        deps/aoo/lib/src/sync.hpp
        deps/aoo/lib/src/time.cpp
        deps/aoo/lib/src/time.hpp
        deps/aoo/lib/src/time_dll.hpp
        deps/aoo/lib/aoo/aoo.h
        deps/aoo/lib/aoo/aoo.hpp
        deps/aoo/lib/aoo/aoo_net.h
        deps/aoo/lib/aoo/aoo_net.hpp
        deps/aoo/lib/aoo/aoo_opus.h
        deps/aoo/lib/aoo/aoo_pcm.h
        deps/aoo/lib/aoo/aoo_types.h
        deps/aoo/lib/aoo/aoo_utils.hpp

        deps/aoo/deps/md5/md5.c
        deps/aoo/deps/md5/md5.h
        deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp
        deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp
        deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp
        deps/aoo/deps/oscpack/osc/OscTypes.cpp
        deps/aoo/deps/oscpack/osc/MessageMappingOscPacketListener.h
        deps/aoo/deps/oscpack/osc/OscException.h
        deps/aoo/deps/oscpack/osc/OscHostEndianness.h
        deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.h
        deps/aoo/deps/oscpack/osc/OscPacketListener.h
        deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.h
        deps/aoo/deps/oscpack/osc/OscReceivedElements.h
        deps/aoo/deps/oscpack/osc/OscTypes.h
    )

    target_sources("${target_name}" PRIVATE
           ${SourceFiles}
           ${AOOSourceFiles}
       )

    if(SONOROOM_THREAD_SAFETY_FLAGS)
        set_source_files_properties(${SourceFiles} PROPERTIES
            COMPILE_OPTIONS "${SONOROOM_THREAD_SAFETY_FLAGS}"
        )
    endif()

    # No, we don't want our source buried in extra nested folders
    set_target_properties("${target_name}" PROPERTIES FOLDER "")

    # The source tree should uhhh, still look like the source tree, yo
    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Source PREFIX "" FILES ${SourceFiles})
    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/deps/aoo PREFIX "aoo" FILES ${AOOSourceFiles})

    # Move the INTERFACE auto-created JUCE library stuff into its own folder
    source_group("JUCE Library Code" REGULAR_EXPRESSION "juce_")


    #target_include_directories("${target_name}"
    #        INTERFACE
    #            $<TARGET_PROPERTY:"${target_name}",INCLUDE_DIRECTORIES>)



    target_include_directories("${target_name}"
        PUBLIC
        ${HEADER_INCLUDES}
    )


    # Require at least C++17 to build `my_target`
    target_compile_features("${target_name}" PRIVATE cxx_std_17)


    # This cleans up the folder organization, especially on Xcode.
    # It tucks the Plugin varieties into a "Targets" folder and generate an Xcode Scheme manually
    # Xcode scheme generation is turned off globally to limit noise from other targets
    # The non-hacky way of doing this is via the global PREDEFINED_TARGETS_FOLDER property
    # However that doesn't seem to be working in Xcode
    # Not all plugin types (au, vst) available on each build type (win, macos, linux)
    foreach(target ${formats} "All")
        if(TARGET ${target_name}_${target})
            set_target_properties(${target_name}_${target} PROPERTIES
                # Tuck the actual plugin targets into a folder where they won't bother us
                FOLDER "Targets"

                # MacOS only: Sets the default executable that Xcode will open on build
                # For this exact path to to work, manually build the AudioPluginHost.xcodeproj in the JUCE subdir
                # XCODE_SCHEME_EXECUTABLE "${CMAKE_CURRENT_SOURCE_DIR}/deps/juce/extras/AudioPluginHost/Builds/MacOSX/build/Debug/AudioPluginHost.app"

                # Let us build the target in Xcode
                XCODE_GENERATE_SCHEME ON)
        endif()
    endforeach()


    target_compile_definitions("${target_name}"
        PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        $<$<OR:$<PLATFORM_ID:Linux>,$<PLATFORM_ID:Darwin>,$<PLATFORM_ID:Windows>>:JUCE_PLUGINHOST_VST3=1>
        $<$<PLATFORM_ID:Darwin>:JUCE_PLUGINHOST_AU=1>
        $<$<PLATFORM_ID:Linux>:JUCE_PLUGINHOST_LV2=1>
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1
	JUCE_USE_WINDOWS_MEDIA_FORMAT=1
        JUCE_LOAD_CURL_SYMBOLS_LAZILY=1
        JUCE_ASIO=1
        JUCE_WASAPI=1
        JUCE_DIRECTSOUND=0
        $<$<PLATFORM_ID:Linux>:JUCE_JACK=1>
        NOMINMAX
        JUCE_ALSA=1
        JUCE_LOAD_CURL_SYMBOLS_LAZILY=1
        FF_AUDIO_ALLOW_ALLOCATIONS_IN_MEASURE_BLOCK=0
        SONOBUS_BUILD_VERSION="${VERSION}"
        ${PLAT_COMPILE_DEFS} )

    juce_add_binary_data("${target_name}_SBData" SOURCES
        Source/GoNotoKurrent-Regular.ttf
	Source/DejaVuSans.ttf
        localization/localized_de.txt
        localization/localized_es.txt
        localization/localized_fr.txt
        localization/localized_it.txt
        localization/localized_ja.txt
        localization/localized_nl.txt
        localization/localized_pt-br.txt
        localization/localized_pt-pt.txt
        localization/localized_ko.txt
        localization/localized_ru.txt
        localization/localized_zh-hans.txt
        localization/localized_zh-hant.txt
        images/bar_click.wav
        images/beat_click.wav
        images/copy_icon.svg
        images/dice_icon_128.png
        images/eye.svg
        images/eye-off.svg
        images/paste_icon.svg
        images/people.png
        images/person.png
        images/x_icon.svg
    )

    set_target_properties(${target_name}_SBData PROPERTIES FOLDER "Targets")

    if (UNIX AND NOT APPLE)
       target_compile_options("${target_name}_SBData"
         PRIVATE
         -fPIC
       )

       if (JUCE_LINUX_TARGET_ARCHITECTURE MATCHES "arm" )
          message(STATUS "ARM platform, adding -march=native")
          target_compile_options(${target_name} PUBLIC
           -march=native
          )
       endif()

       if (TARGET ${target_name}_Standalone)
           # make linux executable all lower case
           string(TOLOWER ${target_name} tmptargname)

           set_target_properties("${target_name}_Standalone"
	     PROPERTIES
	       OUTPUT_NAME ${tmptargname}
           )
       endif()

   endif()


    target_link_libraries("${target_name}"
        PRIVATE
            juce::juce_audio_utils
            juce::juce_dsp
	    juce::juce_cryptography
            juce::juce_audio_plugin_client

            ff_meters

            ${target_name}_SBData

            opus
        PUBLIC
            juce::juce_recommended_config_flags
            sonoroom_lto_flags
        #   juce::juce_recommended_warning_flags
        )

endfunction()

# Link-time optimization policy:
# - AUTO: ThinLTO on Clang/AppleClang (5-10x faster parallel links with similar runtime perf), Full LTO on MSVC/GCC
# - THIN: Clang/AppleClang ThinLTO
# - FULL: JUCE recommended full LTO (-flto / -GL -LTCG)
# - OFF:  Disable LTO (recommended for fast PR CI builds; keeps Xcode 15 workaround on AppleClang)
set(SONOROOM_LTO "AUTO" CACHE STRING "LTO mode: AUTO, THIN, FULL, or OFF")
set_property(CACHE SONOROOM_LTO PROPERTY STRINGS AUTO THIN FULL OFF)

add_library(sonoroom_lto_flags INTERFACE)
string(TOUPPER "${SONOROOM_LTO}" _sonoroom_lto_upper)
if(_sonoroom_lto_upper STREQUAL "OFF")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        target_link_libraries(sonoroom_lto_flags INTERFACE
            $<$<CONFIG:Release>:-Wl,-weak_reference_mismatches,weak>)
    endif()
elseif((_sonoroom_lto_upper STREQUAL "THIN" OR _sonoroom_lto_upper STREQUAL "AUTO")
       AND (CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
       AND NOT (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
    target_compile_options(sonoroom_lto_flags INTERFACE $<$<CONFIG:Release>:-flto=thin>)
    target_link_libraries(sonoroom_lto_flags INTERFACE $<$<CONFIG:Release>:-flto=thin>)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        target_link_libraries(sonoroom_lto_flags INTERFACE
            $<$<CONFIG:Release>:-Wl,-weak_reference_mismatches,weak>)
    endif()
else()
    target_link_libraries(sonoroom_lto_flags INTERFACE juce::juce_recommended_lto_flags)
endif()

# Compile-time Clang thread-safety analysis for first-party SonoRoom sources and tests.
# Enabled on Clang/AppleClang (excluding clang-cl/MSVC frontend) and scoped away from
# vendored JUCE/AOO sources so third-party libraries remain unaffected.
set(SONOROOM_THREAD_SAFETY_FLAGS "")
if((CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
   AND NOT (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
    set(SONOROOM_THREAD_SAFETY_FLAGS
        -Wthread-safety
        -Werror=thread-safety
    )
    # AppleClang 21's negative-capability analysis started rejecting std::mutex /
    # lock_guard patterns in vendored JUCE headers and in first-party headers that
    # older AppleClang (and Linux Clang) accept. Keep the negative capability checks
    # everywhere else and drop them on AppleClang >= 21.
    if(NOT (CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 21))
        list(APPEND SONOROOM_THREAD_SAFETY_FLAGS
            -Wthread-safety-negative
            -Werror=thread-safety-negative
        )
    endif()
endif()

# Primary Standalone target
sono_add_custom_plugin_target(SonoBus SonoRoom "${FormatsToBuild}" FALSE  "NBus")

option(SONOROOM_BUILD_RT_TEST "Build the RealtimeSanitizer audio callback test" OFF)
if(SONOROOM_BUILD_RT_TEST)
    include(scripts/RealtimeSanitizer.cmake)
endif()

option(SONOROOM_BUILD_OBS_PLUGIN "Build SonoRoom OBS Direct source plugin" ON)
if(SONOROOM_BUILD_OBS_PLUGIN AND (WIN32 OR APPLE OR UNIX))
    add_subdirectory(plugins/obs-source EXCLUDE_FROM_ALL)
    if(TARGET SonoBus_Standalone)
        add_dependencies(SonoBus_Standalone sonoroom_obs_source)
        if(APPLE)
            add_custom_command(TARGET SonoBus_Standalone POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory
                        "$<TARGET_BUNDLE_CONTENT_DIR:SonoBus_Standalone>/Resources/obs-plugin"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                        "$<TARGET_BUNDLE_DIR:sonoroom_obs_source>"
                        "$<TARGET_BUNDLE_CONTENT_DIR:SonoBus_Standalone>/Resources/obs-plugin/sonoroom-obs-source.plugin"
                COMMENT "Bundling sonoroom-obs-source.plugin into SonoRoom.app"
            )
        elseif(WIN32)
            add_custom_command(TARGET SonoBus_Standalone POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory
                        "$<TARGET_FILE_DIR:SonoBus_Standalone>/obs-plugin/data/locale"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "$<TARGET_FILE:sonoroom_obs_source>"
                        "$<TARGET_FILE_DIR:SonoBus_Standalone>/obs-plugin/"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                        "${CMAKE_CURRENT_SOURCE_DIR}/plugins/obs-source/data/locale"
                        "$<TARGET_FILE_DIR:SonoBus_Standalone>/obs-plugin/data/locale"
                COMMENT "Bundling sonoroom-obs-source.dll next to SonoRoom.exe"
            )
        endif()
    endif()
endif()

option(SONOROOM_BUILD_TESTS "Build SonoRoom tests" OFF)
if(SONOROOM_BUILD_TESTS)
    enable_testing()
    foreach(_room_test_name IN ITEMS
        room_audio_gate
        room_shared_reverb_host
        room_shared_reverb_send
        room_shared_reverb_sync
        room_device_buffer
        room_jitter_tuning
        room_session_mode
        room_title
        room_safety_guard
        room_audio_watchdog
        room_codec_policy
        room_net_qos
        room_stream_bridge
        room_stream_demand
        room_obs_transport
        room_obs_installer
        room_peer_transfer_rate
        room_peer_network_history
        room_peer_receive_audio
        room_mixer_pan
        room_input_mute
        room_input_gain
        room_loudness_meter
        room_reconnect_state
        room_xml_helpers
        room_fx_chain_preset
        room_vca_group
        room_shared_aux_bus
        room_multitrack_recorder
        room_lock_state
        room_mix_snapshot
        room_pbt_audio
        room_pbt_stateful
        room_pbt_parsers
        room_plugin_scan_manifest
        room_peer_roster
        room_peer_dispatch_index
        room_direct_invite_policy
        room_status_policy
        room_mic_test_latency
        room_persistent_state
        room_drawer_layout
        room_tile_layout
        room_backing_track
        room_tap_tempo
        room_avatar_store
    )
        add_executable(${_room_test_name}_test scripts/test_${_room_test_name}.cpp)
        target_compile_features(${_room_test_name}_test PRIVATE cxx_std_17)
        if(SONOROOM_THREAD_SAFETY_FLAGS)
            target_compile_options(${_room_test_name}_test PRIVATE ${SONOROOM_THREAD_SAFETY_FLAGS})
        endif()
        add_test(NAME ${_room_test_name} COMMAND ${_room_test_name}_test)
    endforeach()

    if(WIN32)
        target_link_libraries(room_net_qos_test PRIVATE ws2_32)
    endif()

    # Share a single compiled JUCE static library across all JUCE unit tests so
    # juce_core (7x -> 1x) and GUI/audio modules (3x -> 1x) are compiled once.
    # Link juce::* PRIVATE so INTERFACE_SOURCES are not propagated to each test
    # executable, and expose only the headers/definitions needed by test sources.
    add_library(sonoroom_test_juce STATIC)
    target_compile_features(sonoroom_test_juce PUBLIC cxx_std_17)
    target_compile_definitions(sonoroom_test_juce
        PUBLIC
            JUCE_USE_CURL=0
            JUCE_WEB_BROWSER=0
            JUCE_STANDALONE_APPLICATION=1
        INTERFACE
            JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
            JUCE_MODULE_AVAILABLE_juce_core=1
            JUCE_MODULE_AVAILABLE_juce_events=1
            JUCE_MODULE_AVAILABLE_juce_data_structures=1
            JUCE_MODULE_AVAILABLE_juce_graphics=1
            JUCE_MODULE_AVAILABLE_juce_gui_basics=1
            JUCE_MODULE_AVAILABLE_juce_gui_extra=1
            JUCE_MODULE_AVAILABLE_juce_audio_basics=1
            JUCE_MODULE_AVAILABLE_juce_audio_formats=1
            JUCE_MODULE_AVAILABLE_juce_audio_processors_headless=1
            JUCE_MODULE_AVAILABLE_juce_audio_processors=1
            JUCE_MODULE_AVAILABLE_juce_dsp=1
            $<IF:$<CONFIG:Debug>,DEBUG=1 _DEBUG=1,NDEBUG=1 _NDEBUG=1>
            $<$<OR:$<PLATFORM_ID:Linux>,$<PLATFORM_ID:FreeBSD>,$<PLATFORM_ID:OpenBSD>,$<PLATFORM_ID:NetBSD>>:LINUX=1>
            $<$<PLATFORM_ID:Windows>:_CONSOLE=1>
    )
    target_include_directories(sonoroom_test_juce
        INTERFACE
            "${CMAKE_CURRENT_SOURCE_DIR}/deps/juce/modules"
    )
    target_link_libraries(sonoroom_test_juce
        PRIVATE
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_dsp
    )

    set(_sonoroom_test_juce_header_dir "${CMAKE_CURRENT_BINARY_DIR}/sonoroom_test_juce_include")
    file(CONFIGURE
        OUTPUT "${_sonoroom_test_juce_header_dir}/JuceHeader.h"
        CONTENT
"#pragma once
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_graphics/juce_graphics.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#if !defined(DONT_SET_USING_JUCE_NAMESPACE)
 using namespace juce;
#endif
"
    )

    add_executable(room_invite_test scripts/test_room_invite.cpp)
    target_link_libraries(room_invite_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_invite COMMAND room_invite_test)

    add_executable(room_pbt_juce_test scripts/test_room_pbt_juce.cpp)
    target_include_directories(room_pbt_juce_test PRIVATE "${_sonoroom_test_juce_header_dir}")
    target_link_libraries(room_pbt_juce_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_pbt_juce COMMAND room_pbt_juce_test)

    find_package(Threads REQUIRED)
    target_link_libraries(room_shared_reverb_host_test PRIVATE Threads::Threads)
    target_link_libraries(room_shared_reverb_sync_test PRIVATE Threads::Threads)
    target_link_libraries(room_obs_transport_test PRIVATE Threads::Threads)
    target_link_libraries(room_multitrack_recorder_test PRIVATE Threads::Threads)
    target_link_libraries(room_pbt_stateful_test PRIVATE Threads::Threads)
    target_link_libraries(room_peer_roster_test PRIVATE Threads::Threads)
    target_link_libraries(room_backing_track_test PRIVATE Threads::Threads)
    target_link_libraries(room_persistent_state_test PRIVATE Threads::Threads)

    add_library(sonoroom_test_aoo_pcm STATIC
        deps/aoo/lib/src/sink.cpp
        deps/aoo/lib/src/source.cpp
        deps/aoo/lib/src/common.cpp
        deps/aoo/lib/src/codec_pcm.cpp
        deps/aoo/lib/src/sync.cpp
        deps/aoo/lib/src/time.cpp
        deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp
        deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp
        deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp
        deps/aoo/deps/oscpack/osc/OscTypes.cpp
    )
    target_include_directories(sonoroom_test_aoo_pcm PUBLIC deps/aoo/lib deps/aoo/deps)
    target_compile_definitions(sonoroom_test_aoo_pcm PUBLIC USE_CODEC_OPUS=0 AOO_TIMEFILTER_CHECK=0 AOO_STATIC)
    target_compile_features(sonoroom_test_aoo_pcm PUBLIC cxx_std_17)
    target_link_libraries(sonoroom_test_aoo_pcm PUBLIC Threads::Threads)

    add_executable(aoo_sink_detach_test scripts/test_aoo_sink_detach.cpp)
    target_link_libraries(aoo_sink_detach_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_sink_detach COMMAND aoo_sink_detach_test)

    add_executable(aoo_sink_needs_send_test scripts/test_aoo_sink_needs_send.cpp)
    target_link_libraries(aoo_sink_needs_send_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_sink_needs_send COMMAND aoo_sink_needs_send_test)

    add_executable(aoo_sink_limits_test scripts/test_aoo_sink_limits.cpp)
    target_include_directories(aoo_sink_limits_test PRIVATE Source)
    target_link_libraries(aoo_sink_limits_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_sink_limits COMMAND aoo_sink_limits_test)

    add_executable(aoo_sink_channel_bounds_test scripts/test_aoo_sink_channel_bounds.cpp)
    target_link_libraries(aoo_sink_channel_bounds_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_sink_channel_bounds COMMAND aoo_sink_channel_bounds_test)

    add_executable(aoo_direct_invite_guard_test scripts/test_aoo_direct_invite_guard.cpp)
    target_link_libraries(aoo_direct_invite_guard_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_direct_invite_guard COMMAND aoo_direct_invite_guard_test)

    add_executable(aoo_pcm_validation_test scripts/test_aoo_pcm_validation.cpp)
    target_link_libraries(aoo_pcm_validation_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_pcm_validation COMMAND aoo_pcm_validation_test)

    add_executable(aoo_codec_change_test scripts/test_aoo_codec_change.cpp)
    target_link_libraries(aoo_codec_change_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_codec_change COMMAND aoo_codec_change_test)

    add_executable(aoo_packet_bounds_test scripts/test_aoo_packet_bounds.cpp)
    target_link_libraries(aoo_packet_bounds_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_packet_bounds COMMAND aoo_packet_bounds_test)

    add_executable(aoo_osc_bounds_test scripts/test_aoo_osc_bounds.cpp)
    target_link_libraries(aoo_osc_bounds_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_osc_bounds COMMAND aoo_osc_bounds_test)

    add_executable(aoo_format_bounds_test scripts/test_aoo_format_bounds.cpp)
    target_link_libraries(aoo_format_bounds_test PRIVATE sonoroom_test_aoo_pcm)
    add_test(NAME aoo_format_bounds COMMAND aoo_format_bounds_test)

    if(NOT WIN32)
        add_executable(aoo_transport_mode_test
            scripts/test_aoo_transport_mode.cpp
            deps/aoo/lib/src/client.cpp
            deps/aoo/lib/src/server.cpp
            deps/aoo/lib/src/net_utils.cpp
            deps/aoo/lib/src/time.cpp
            deps/aoo/lib/src/common.cpp
            deps/aoo/lib/src/sync.cpp
            deps/aoo/lib/src/codec_pcm.cpp
            deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp
            deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp
            deps/aoo/deps/oscpack/osc/OscTypes.cpp
            deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp
            deps/aoo/deps/md5/md5.c
        )
        target_include_directories(aoo_transport_mode_test PRIVATE deps/aoo/lib deps/aoo/deps)
        target_compile_definitions(aoo_transport_mode_test PRIVATE USE_CODEC_OPUS=0 AOO_TIMEFILTER_CHECK=0 AOO_STATIC)
        target_compile_features(aoo_transport_mode_test PRIVATE cxx_std_17)
        target_link_libraries(aoo_transport_mode_test PRIVATE Threads::Threads)
        add_test(NAME aoo_transport_mode COMMAND aoo_transport_mode_test)

        add_executable(aoo_server_limits_test
            scripts/test_aoo_server_limits.cpp
            deps/aoo/lib/src/client.cpp
            deps/aoo/lib/src/server.cpp
            deps/aoo/lib/src/net_utils.cpp
            deps/aoo/lib/src/time.cpp
            deps/aoo/lib/src/common.cpp
            deps/aoo/lib/src/sync.cpp
            deps/aoo/lib/src/codec_pcm.cpp
            deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp
            deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp
            deps/aoo/deps/oscpack/osc/OscTypes.cpp
            deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp
            deps/aoo/deps/md5/md5.c
        )
        target_include_directories(aoo_server_limits_test PRIVATE deps/aoo/lib deps/aoo/lib/src deps/aoo/deps)
        target_compile_definitions(aoo_server_limits_test PRIVATE USE_CODEC_OPUS=0 AOO_TIMEFILTER_CHECK=0 AOO_STATIC)
        target_compile_features(aoo_server_limits_test PRIVATE cxx_std_17)
        target_link_libraries(aoo_server_limits_test PRIVATE Threads::Threads)
        add_test(NAME aoo_server_limits COMMAND aoo_server_limits_test)
    endif()

    add_executable(room_opus_dred_test
        scripts/test_room_opus_dred.cpp
        deps/aoo/lib/src/codec_opus.cpp
        deps/aoo/lib/src/codec_pcm.cpp
        deps/aoo/lib/src/common.cpp
        deps/aoo/lib/src/sync.cpp
        deps/aoo/lib/src/time.cpp
    )
    target_include_directories(room_opus_dred_test PRIVATE deps/aoo/lib deps/aoo/lib/src deps/aoo/deps deps/aoo/lib/aoo)
    target_compile_definitions(room_opus_dred_test PRIVATE USE_CODEC_OPUS=1 AOO_STATIC)
    target_compile_features(room_opus_dred_test PRIVATE cxx_std_17)
    target_link_libraries(room_opus_dred_test PRIVATE opus Threads::Threads)
    add_test(NAME room_opus_dred COMMAND room_opus_dred_test)

    add_executable(aoo_format_bounds_opus_test
        scripts/test_aoo_format_bounds.cpp
        deps/aoo/lib/src/sink.cpp
        deps/aoo/lib/src/source.cpp
        deps/aoo/lib/src/common.cpp
        deps/aoo/lib/src/codec_pcm.cpp
        deps/aoo/lib/src/codec_opus.cpp
        deps/aoo/lib/src/sync.cpp
        deps/aoo/lib/src/time.cpp
        deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp
        deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp
        deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp
        deps/aoo/deps/oscpack/osc/OscTypes.cpp
    )
    target_include_directories(aoo_format_bounds_opus_test PRIVATE deps/aoo/lib deps/aoo/deps)
    target_compile_definitions(aoo_format_bounds_opus_test PRIVATE USE_CODEC_OPUS=1 AOO_TIMEFILTER_CHECK=0 AOO_STATIC)
    target_compile_features(aoo_format_bounds_opus_test PRIVATE cxx_std_17)
    target_link_libraries(aoo_format_bounds_opus_test PRIVATE opus Threads::Threads)
    add_test(NAME aoo_format_bounds_opus COMMAND aoo_format_bounds_opus_test)

    add_executable(release_update_test scripts/test_release_update.cpp)
    target_link_libraries(release_update_test PRIVATE sonoroom_test_juce)
    add_test(NAME release_update COMMAND release_update_test)

    add_executable(room_localization_test scripts/test_room_localization.cpp)
    target_link_libraries(room_localization_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_localization COMMAND room_localization_test "${CMAKE_CURRENT_SOURCE_DIR}/localization/localized_zh-hant.txt")

    add_executable(metronome_test scripts/test_metronome.cpp Source/Metronome.cpp)
    target_include_directories(metronome_test PRIVATE "${_sonoroom_test_juce_header_dir}")
    target_link_libraries(metronome_test PRIVATE sonoroom_test_juce)
    add_test(NAME metronome COMMAND metronome_test)

    add_executable(room_effect_presets_test scripts/test_room_effect_presets.cpp)
    target_link_libraries(room_effect_presets_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_effect_presets COMMAND room_effect_presets_test)

    add_executable(room_plugin_scan_test scripts/test_room_plugin_scan.cpp)
    target_link_libraries(room_plugin_scan_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_plugin_scan COMMAND room_plugin_scan_test)

    add_executable(room_undo_and_ghost_test scripts/test_room_undo_and_ghost.cpp)
    target_link_libraries(room_undo_and_ghost_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_undo_and_ghost COMMAND room_undo_and_ghost_test)

    add_executable(room_render_cache_test scripts/test_room_render_cache.cpp)
    target_include_directories(room_render_cache_test PRIVATE "${_sonoroom_test_juce_header_dir}")
    target_link_libraries(room_render_cache_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_render_cache COMMAND room_render_cache_test)

    add_executable(room_input_dynamics_test scripts/test_room_input_dynamics.cpp)
    target_link_libraries(room_input_dynamics_test PRIVATE sonoroom_test_juce)
    add_test(NAME room_input_dynamics COMMAND room_input_dynamics_test)

    add_executable(channel_group_bounds_test
        scripts/test_channel_group_bounds.cpp
        Source/ChannelGroup.cpp
        Source/EffectParams.cpp
    )
    target_include_directories(channel_group_bounds_test PRIVATE "${_sonoroom_test_juce_header_dir}")
    target_link_libraries(channel_group_bounds_test PRIVATE sonoroom_test_juce)
    add_test(NAME channel_group_bounds COMMAND channel_group_bounds_test)

    add_executable(rt_peer_metering_perf_test
        scripts/test_rt_peer_metering_perf.cpp
        Source/ChannelGroup.cpp
        Source/EffectParams.cpp
    )
    target_include_directories(rt_peer_metering_perf_test PRIVATE "${_sonoroom_test_juce_header_dir}")
    target_link_libraries(rt_peer_metering_perf_test PRIVATE sonoroom_test_juce)
    add_test(NAME rt_peer_metering_perf COMMAND rt_peer_metering_perf_test)

    add_executable(room_mixer_polling_test scripts/test_room_mixer_polling.cpp)
    target_compile_features(room_mixer_polling_test PRIVATE cxx_std_17)
    target_include_directories(room_mixer_polling_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_mixer_polling_test PRIVATE SonoBus)
    add_test(NAME room_mixer_polling COMMAND room_mixer_polling_test)

    add_executable(room_live_mode_test scripts/test_room_live_mode.cpp)
    target_compile_features(room_live_mode_test PRIVATE cxx_std_17)
    target_include_directories(room_live_mode_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    add_test(NAME room_live_mode COMMAND room_live_mode_test)

    add_executable(room_persistent_state_integration_test scripts/test_room_persistent_state_integration.cpp)
    target_compile_features(room_persistent_state_integration_test PRIVATE cxx_std_17)
    target_include_directories(room_persistent_state_integration_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_persistent_state_integration_test PRIVATE SonoBus)
    add_test(NAME room_persistent_state_integration COMMAND room_persistent_state_integration_test)

    add_executable(room_stream_output_test scripts/test_room_stream_output.cpp)
    target_compile_features(room_stream_output_test PRIVATE cxx_std_17)
    target_include_directories(room_stream_output_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_stream_output_test PRIVATE SonoBus)
    add_test(NAME room_stream_output COMMAND room_stream_output_test)

    add_executable(room_local_input_chain_test scripts/test_room_local_input_chain.cpp)
    target_compile_features(room_local_input_chain_test PRIVATE cxx_std_17)
    target_include_directories(room_local_input_chain_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_local_input_chain_test PRIVATE SonoBus)
    add_test(NAME room_local_input_chain COMMAND room_local_input_chain_test)

    add_executable(room_stream_idle_gating_test scripts/test_room_stream_idle_gating.cpp)
    target_compile_features(room_stream_idle_gating_test PRIVATE cxx_std_17)
    target_include_directories(room_stream_idle_gating_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_stream_idle_gating_test PRIVATE SonoBus)
    add_test(NAME room_stream_idle_gating COMMAND room_stream_idle_gating_test)

    add_executable(room_home_progressive_test scripts/test_room_home_progressive.cpp)
    target_compile_features(room_home_progressive_test PRIVATE cxx_std_17)
    target_include_directories(room_home_progressive_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_home_progressive_test PRIVATE SonoBus)
    add_test(NAME room_home_progressive COMMAND room_home_progressive_test)
    add_executable(editor_shortcuts_test scripts/test_editor_shortcuts.cpp)
    target_compile_features(editor_shortcuts_test PRIVATE cxx_std_17)
    target_include_directories(editor_shortcuts_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(editor_shortcuts_test PRIVATE SonoBus)
    add_test(NAME editor_shortcuts COMMAND editor_shortcuts_test)
    if(APPLE)
        set_tests_properties(room_home_progressive editor_shortcuts PROPERTIES ENVIRONMENT "MallocScribble=1")
    elseif(UNIX)
        set_tests_properties(room_home_progressive editor_shortcuts PROPERTIES ENVIRONMENT "MALLOC_PERTURB_=170")
    endif()
    add_executable(room_status_banner_test scripts/test_room_status_banner.cpp)
    target_compile_features(room_status_banner_test PRIVATE cxx_std_17)
    target_include_directories(room_status_banner_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_status_banner_test PRIVATE SonoBus)
    add_test(NAME room_status_banner COMMAND room_status_banner_test)

    add_executable(room_mic_test_and_peer_jitter_test scripts/test_room_mic_test_and_peer_jitter.cpp)
    target_compile_features(room_mic_test_and_peer_jitter_test PRIVATE cxx_std_17)
    target_include_directories(room_mic_test_and_peer_jitter_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_mic_test_and_peer_jitter_test PRIVATE SonoBus)
    add_test(NAME room_mic_test_and_peer_jitter COMMAND room_mic_test_and_peer_jitter_test)

    add_executable(room_recording_lifecycle_test scripts/test_room_recording_lifecycle.cpp)
    target_compile_features(room_recording_lifecycle_test PRIVATE cxx_std_17)
    target_include_directories(room_recording_lifecycle_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_recording_lifecycle_test PRIVATE SonoBus)
    add_test(NAME room_recording_lifecycle COMMAND room_recording_lifecycle_test)
    add_executable(room_osc_auth_test scripts/test_room_osc_auth.cpp)
    target_compile_features(room_osc_auth_test PRIVATE cxx_std_17)
    target_include_directories(room_osc_auth_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
    target_link_libraries(room_osc_auth_test PRIVATE SonoBus)
    add_test(NAME room_osc_auth COMMAND room_osc_auth_test)

    if(SONOROOM_THREAD_SAFETY_FLAGS)
        foreach(_first_party_test_target IN ITEMS
            room_invite_test
            room_pbt_juce_test
            aoo_sink_detach_test
            aoo_sink_needs_send_test
            release_update_test
            room_localization_test
            metronome_test
            room_effect_presets_test
            room_undo_and_ghost_test
            room_render_cache_test
            room_input_dynamics_test
            channel_group_bounds_test
            rt_peer_metering_perf_test
            room_mixer_polling_test
            room_live_mode_test
            room_persistent_state_integration_test
            room_stream_output_test
            room_local_input_chain_test
            room_stream_idle_gating_test
            room_home_progressive_test
            editor_shortcuts_test
            room_status_banner_test
            room_mic_test_and_peer_jitter_test
            room_recording_lifecycle_test
            room_osc_auth_test
        )
            target_compile_options(${_first_party_test_target} PRIVATE ${SONOROOM_THREAD_SAFETY_FLAGS})
        endforeach()
    endif()
endif()
