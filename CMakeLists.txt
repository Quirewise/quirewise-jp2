cmake_minimum_required(VERSION 3.21)
project(QuirewiseJp2 VERSION 0.14.0 LANGUAGES C)

# Quirewise JP2: a standalone JPEG 2000 (ISO/IEC 15444-1) decoder with no
# dependencies. Standalone package; the PDF reader calls it directly.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

option(QUIREWISE_JP2_BUILD_SHARED "Build as a shared library" OFF)
option(QUIREWISE_JP2_BUILD_TOOL "Build the jp2cmd command line tool" ON)

if(QUIREWISE_JP2_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

if(NOT TARGET Quirewise::Types)
    if(QUIREWISE_TYPES_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_TYPES_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-types")
    else()
        find_package(QuirewiseTypes CONFIG REQUIRED)
    endif()
endif()

add_library(quirewise_jp2 ${QW_LIBRARY_TYPE}
    src/jp2_codec.c
    src/jp2_parser.c
    src/jp2_boxes.c
    src/jp2_packets.c
    src/jp2_decode.c
    src/jp2_validate.c
    src/jp2_packet_progression.c
    src/jp2_packet_header.c
    src/jp2_tier1_decoder.c
    src/jp2_tier1_model.c
    src/jp2_dwt.c
    src/jp2_packet_body.c
    src/jp2_mq.c
    src/jp2_packed_headers.c)
add_library(Quirewise::Jp2 ALIAS quirewise_jp2)
set_target_properties(quirewise_jp2 PROPERTIES
    EXPORT_NAME Jp2
    OUTPUT_NAME quirewise_jp2
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_link_libraries(quirewise_jp2 PUBLIC Quirewise::Types)
target_compile_features(quirewise_jp2 PUBLIC c_std_11)
target_include_directories(quirewise_jp2
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/internal")
# The marker parsers contain deliberate 32-bit overflow guards that the
# compiler can prove dead on 64-bit; silence that one diagnostic, and only for
# GCC/Clang (MSVC would reject the flag).
if(NOT MSVC)
    set_source_files_properties(
        src/jp2_parser.c src/jp2_boxes.c src/jp2_packets.c src/jp2_decode.c
        src/jp2_validate.c src/jp2_packet_header.c src/jp2_packet_progression.c
        PROPERTIES COMPILE_OPTIONS "-Wno-type-limits")
endif()

if(MSVC)
    target_compile_options(quirewise_jp2 PRIVATE /W4)
else()
    # The extracted parser predates the stricter flag set; keep the historic
    # warning level here rather than rewriting 200 KB of tables.
    target_compile_options(quirewise_jp2 PRIVATE -Wall -Wextra)
endif()

if(QUIREWISE_JP2_BUILD_TOOL)
    add_executable(jp2cmd tools/jp2tool.c)
    target_compile_features(jp2cmd PRIVATE c_std_11)
    target_link_libraries(jp2cmd PRIVATE Quirewise::Jp2)
    if(MSVC)
        target_compile_options(jp2cmd PRIVATE /W4)
    else()
        target_compile_options(jp2cmd PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    install(TARGETS jp2cmd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(TARGETS quirewise_jp2 EXPORT QuirewiseJp2Targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT QuirewiseJp2Targets
    NAMESPACE Quirewise::
    FILE QuirewiseJp2Targets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseJp2)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewiseJp2Config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseJp2Config.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseJp2)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseJp2ConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseJp2Config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseJp2ConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseJp2)

if(BUILD_TESTING)
    function(qw_jp2_test name source)
        add_executable(${name} ${source})
        target_compile_features(${name} PRIVATE c_std_11)
        target_link_libraries(${name} PRIVATE Quirewise::Jp2)
        target_include_directories(${name} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/internal")
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QW_JP2_DATA_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/jp2")
    endfunction()

    qw_jp2_test(quirewise_jp2_alpha_test tests/jp2_alpha_test.c)
qw_jp2_test(quirewise_jp2_mq_test tests/jp2_mq_test.c)
    qw_jp2_test(quirewise_jp2_dwt_test tests/jp2_dwt_test.c)
    qw_jp2_test(quirewise_jp2_tier1_model_test tests/jp2_tier1_model_test.c)
    qw_jp2_test(quirewise_jp2_tier1_decoder_test tests/jp2_tier1_decoder_test.c)
    qw_jp2_test(quirewise_jp2_packed_headers_test tests/jp2_packed_headers_test.c)
    qw_jp2_test(quirewise_jp2_packet_header_test tests/jp2_packet_header_test.c)
    qw_jp2_test(quirewise_jp2_packet_body_test tests/jp2_packet_body_test.c)
    qw_jp2_test(quirewise_jp2_packet_progression_test
                tests/jp2_packet_progression_test.c)
    qw_jp2_test(quirewise_jp2_fuzz_smoke tests/jp2_fuzz_smoke.c)

    if(TARGET jp2cmd)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME quirewise_jp2_tool
                COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/jp2_tool_test.py"
                        "$<TARGET_FILE:jp2cmd>"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/jp2")
        else()
            message(STATUS "Python3 not found; quirewise_jp2_tool is skipped")
        endif()
    endif()
endif()
