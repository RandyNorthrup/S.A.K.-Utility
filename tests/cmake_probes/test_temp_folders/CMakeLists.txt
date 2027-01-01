# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Each test's own TMP and TEMP folder and the temp_leak fixture (cmake/SakTestTempFolders.cmake),
# on a probe project whose tests are never run. tests/CMakeLists.txt configures one case per test
# (SAK_PROBE_CASE) and reads the output. As in the real tree, the fixture's two tests,
# temp_leak_reset and temp_leak_check, are registered first; they and three tests are given
# folders, one of the three in a subdirectory (sub/), and then:
#
#   accepted                 nothing else: the check passes and counts the five, and the three
#                            that require the fixture, and probe_b's folder is its TMP and TEMP and
#                            holds the marker naming it, and the root is its
#                            GIT_CEILING_DIRECTORIES
#   unlisted_refused         a sixth test, requiring the fixture (and git stopped at the root) but
#                            given no folder, stops configure, named
#   subdirectory_refused     the subdirectory's test is given no folder: configure stops, naming it
#   wrong_marker_refused     probe_b's marker names probe_a: configure stops, naming probe_b
#   tmp_temp_differ_refused  probe_b's TEMP set again, to another folder: configure stops, naming it
#   modification_refused     probe_b's TEMP changed by ENVIRONMENT_MODIFICATION: configure stops,
#                            naming it
#   ceiling_refused          probe_b's GIT_CEILING_DIRECTORIES set again, to another folder:
#                            configure stops, naming it
#   unrequired_refused       probe_b's FIXTURES_REQUIRED set again, to another fixture only:
#                            configure stops, naming it
#
# No language is enabled, so no compiler is looked for.

cmake_minimum_required(VERSION 3.28)
project(sak_test_temp_folders_probe LANGUAGES NONE)

if(NOT SAK_SOURCE_DIR OR NOT SAK_PROBE_CASE)
    message(FATAL_ERROR "Pass -DSAK_SOURCE_DIR=<S.A.K. source> and -DSAK_PROBE_CASE=<case>.")
endif()
list(APPEND CMAKE_MODULE_PATH "${SAK_SOURCE_DIR}/cmake")
include(SakTestTempFolders)

enable_testing()
set(probe_root "${CMAKE_BINARY_DIR}/tt")
sak_use_test_temp_root("${probe_root}")
sak_add_temp_leak_tests("${probe_root}")
add_test(NAME probe_a COMMAND "${CMAKE_COMMAND}" -E true)
add_test(NAME probe_b COMMAND "${CMAKE_COMMAND}" -E true)
sak_give_test_temp_folder(probe_a "${probe_root}" 0)
sak_give_test_temp_folder(probe_b "${probe_root}" 1)
sak_give_test_temp_folder(temp_leak_reset "${probe_root}" 3)
sak_give_test_temp_folder(temp_leak_check "${probe_root}" 4)
add_subdirectory(sub)

if(SAK_PROBE_CASE STREQUAL "accepted")
    file(TO_NATIVE_PATH "${probe_root}/001" expected)
    file(TO_NATIVE_PATH "${probe_root}" ceiling)
    get_test_property(probe_b ENVIRONMENT environment)
    if(NOT environment STREQUAL
       "TMP=${expected};TEMP=${expected};GIT_CEILING_DIRECTORIES=${ceiling}")
        message(FATAL_ERROR "probe_b's ENVIRONMENT is '${environment}', not TMP and TEMP "
                            "${expected} and GIT_CEILING_DIRECTORIES ${ceiling}")
    endif()
    file(READ "${probe_root}/001/_test.txt" marker)
    if(NOT marker STREQUAL "probe_b\n")
        message(FATAL_ERROR "${probe_root}/001/_test.txt holds '${marker}', not probe_b")
    endif()
    message(STATUS "probe_b has TMP and TEMP ${expected}, whose marker names it, and "
                   "GIT_CEILING_DIRECTORIES ${ceiling}")
elseif(SAK_PROBE_CASE STREQUAL "unlisted_refused")
    # It requires the fixture and git stops at the root, so only its missing folder stops
    # configure.
    add_test(NAME probe_unlisted COMMAND "${CMAKE_COMMAND}" -E true)
    file(TO_NATIVE_PATH "${probe_root}" ceiling)
    set_property(TEST probe_unlisted PROPERTY ENVIRONMENT "GIT_CEILING_DIRECTORIES=${ceiling}")
    set_tests_properties(probe_unlisted PROPERTIES FIXTURES_REQUIRED temp_leak)
elseif(SAK_PROBE_CASE STREQUAL "wrong_marker_refused")
    file(WRITE "${probe_root}/001/_test.txt" "probe_a\n")
elseif(SAK_PROBE_CASE STREQUAL "tmp_temp_differ_refused")
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}/elsewhere" elsewhere)
    set_property(TEST probe_b APPEND PROPERTY ENVIRONMENT "TEMP=${elsewhere}")
elseif(SAK_PROBE_CASE STREQUAL "modification_refused")
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}/elsewhere" elsewhere)
    set_property(TEST probe_b APPEND PROPERTY ENVIRONMENT_MODIFICATION "TEMP=set:${elsewhere}")
elseif(SAK_PROBE_CASE STREQUAL "ceiling_refused")
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}/elsewhere" elsewhere)
    set_property(TEST probe_b APPEND PROPERTY ENVIRONMENT "GIT_CEILING_DIRECTORIES=${elsewhere}")
elseif(SAK_PROBE_CASE STREQUAL "unrequired_refused")
    set_tests_properties(probe_b PROPERTIES FIXTURES_REQUIRED another_fixture)
elseif(NOT SAK_PROBE_CASE STREQUAL "subdirectory_refused")
    message(FATAL_ERROR "Unknown SAK_PROBE_CASE '${SAK_PROBE_CASE}'.")
endif()
