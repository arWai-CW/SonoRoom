include(CheckCXXCompilerFlag)
set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=realtime)
check_cxx_compiler_flag("-fsanitize=realtime" SONOROOM_HAS_RTSAN)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(NOT SONOROOM_HAS_RTSAN)
    message(FATAL_ERROR "sonoroom_rt_test requires a Clang toolchain with -fsanitize=realtime")
endif()

enable_testing()
add_executable(sonoroom_rt_test "${CMAKE_CURRENT_LIST_DIR}/test_sonoroom_rt.cpp")
target_compile_features(sonoroom_rt_test PRIVATE cxx_std_17)
target_include_directories(sonoroom_rt_test PRIVATE $<TARGET_PROPERTY:SonoBus,INCLUDE_DIRECTORIES>)
target_compile_definitions(sonoroom_rt_test PRIVATE $<TARGET_PROPERTY:SonoBus,COMPILE_DEFINITIONS>)
target_compile_options(sonoroom_rt_test PRIVATE -fsanitize=realtime)
target_link_options(SonoBus INTERFACE -fsanitize=realtime)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 21)
    # LLVM 20's unversioned condition-variable interceptors can replace incompatible
    # glibc compatibility symbols in DSOs. Keep the interceptors local to this executable.
    set(rt_exports "${CMAKE_CURRENT_LIST_DIR}/realtime-sanitizer.map")
    target_link_options(sonoroom_rt_test PRIVATE "LINKER:--version-script=${rt_exports}")
    set_property(TARGET sonoroom_rt_test APPEND PROPERTY LINK_DEPENDS "${rt_exports}")
endif()
target_link_libraries(sonoroom_rt_test PRIVATE SonoBus)
foreach(_rt_source
        Source/SonobusPluginProcessor.cpp
        Source/SonobusPluginProcessorAudio.cpp
        Source/SonobusPluginProcessorMedia.cpp
        Source/SonobusPluginProcessorNetwork.cpp
        Source/SonobusPluginProcessorOscChat.cpp
        Source/SonobusPluginProcessorPeerControls.cpp
        Source/SonobusPluginProcessorPeers.cpp
        Source/SonobusPluginProcessorState.cpp)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/${_rt_source}"
        PROPERTIES COMPILE_DEFINITIONS SONOROOM_RTSAN
                   COMPILE_OPTIONS "-fsanitize=realtime;-fno-inline-functions;-fno-optimize-sibling-calls")
endforeach()
add_test(NAME sonoroom_rt COMMAND sonoroom_rt_test)
string(REGEX MATCH "^[0-9]+" rt_clang_major "${CMAKE_CXX_COMPILER_VERSION}")
find_program(RTSAN_SYMBOLIZER NAMES llvm-symbolizer-${rt_clang_major} llvm-symbolizer REQUIRED)
set(rt_options "halt_on_error=true:suppressions=${CMAKE_CURRENT_LIST_DIR}/realtime-sanitizer.supp")
set_tests_properties(sonoroom_rt PROPERTIES
    ENVIRONMENT "RTSAN_OPTIONS=${rt_options}:external_symbolizer_path=${RTSAN_SYMBOLIZER}" TIMEOUT 90)
