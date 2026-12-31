# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Each test's own TMP and TEMP folder in the build tree (tests/CMakeLists.txt, SAK_TEST_TEMP_ROOT),
# so a test's temporary files never reach the person's %TEMP%.
#
#   sak_use_test_temp_root(<root>)
#       The folders are made under <root>, an absolute CMake path. When the top-level directory
#       ends, configure fails if any test registered in any directory has no folder of its own
#       there: TMP and TEMP the same folder under <root>, holding a _test.txt that names the test.
#       It fails too if a test's GIT_CEILING_DIRECTORIES is not <root>.
#
#   sak_add_temp_leak_tests(<root>)
#       Register temp_leak_reset and temp_leak_check (cmake/temp_leak.cmake), the setup and the
#       cleanup of the temp_leak fixture: before any test that requires it, the reset empties every
#       folder under <root>; after the last of them, the check fails if a test left anything in
#       its folder. Call it before giving any test a folder.
#
#   sak_give_test_temp_folder(<test> <root> <index>)
#       Make <root>/<key>, <key> being <index> (0 to 999) as three digits, with a _test.txt naming
#       <test>, and set it as <test>'s TMP and TEMP. A short key rather than the test's name,
#       because some tests count the characters of their temporary folder. And set <root> as the
#       test's GIT_CEILING_DIRECTORIES: a build tree usually sits inside the source checkout, and
#       git run in a test's temporary folder would otherwise find that checkout, where the user's
#       %TEMP% is in no work tree at all (scripts/web_bundle_manifest.py takes a folder in no work
#       tree for one that no checkout converts; a git command that writes would change the
#       checkout). A repository a test makes in its own folder is still found. Unless <test>
#       is the temp_leak fixture's setup or cleanup, it requires that fixture. When the
#       top-level directory ends, configure fails if any other test does not require it.
#
# tests/cmake_probes/test_temp_folders proves them on a probe project (test_temp_folders_*).

include_guard(GLOBAL)

function(sak_add_temp_leak_tests root)
    foreach(step IN ITEMS reset check)
        add_test(NAME temp_leak_${step}
                 COMMAND "${CMAKE_COMMAND}" "-DSAK_TEMP_LEAK_STEP=${step}"
                         "-DSAK_TEMP_LEAK_ROOT=${root}"
                         -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/temp_leak.cmake")
    endforeach()
    set_tests_properties(temp_leak_reset PROPERTIES FIXTURES_SETUP temp_leak)
    set_tests_properties(temp_leak_check PROPERTIES FIXTURES_CLEANUP temp_leak)
endfunction()

function(sak_use_test_temp_root root)
    if(NOT IS_ABSOLUTE "${root}")
        message(FATAL_ERROR "The test temporary folder root must be an absolute path: ${root}")
    endif()
    set_property(GLOBAL PROPERTY SAK_TEST_TEMP_ROOT_IN_USE "${root}")
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL sak_check_test_temp_folders)
endfunction()

function(sak_give_test_temp_folder test root index)
    if(NOT index MATCHES "^[0-9]+$" OR index GREATER 999)
        message(FATAL_ERROR "${test}: temporary folder key ${index} is not 0 to 999; make the keys "
                            "four digits in cmake/SakTestTempFolders.cmake")
    endif()
    math(EXPR key "${index} + 1000")
    string(SUBSTRING "${key}" 1 3 key)
    set(folder "${root}/${key}")
    file(MAKE_DIRECTORY "${folder}")
    file(WRITE "${folder}/_test.txt" "${test}\n")
    file(TO_NATIVE_PATH "${folder}" native)
    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "TMP=${native}" "TEMP=${native}")
    file(TO_NATIVE_PATH "${root}" native_root)
    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "GIT_CEILING_DIRECTORIES=${native_root}")
    get_test_property(${test} FIXTURES_SETUP sets_up)
    get_test_property(${test} FIXTURES_CLEANUP cleans_up)
    if(NOT "temp_leak" IN_LIST sets_up AND NOT "temp_leak" IN_LIST cleans_up)
        set_property(TEST ${test} APPEND PROPERTY FIXTURES_REQUIRED temp_leak)
    endif()
endfunction()

# Every test registered in any directory, its TMP and TEMP read from its ENVIRONMENT (the last of
# each, as ctest applies them): both the same folder under the root, holding the marker that names
# the test, and no ENVIRONMENT_MODIFICATION of either (ctest applies those afterwards). Its
# GIT_CEILING_DIRECTORIES, read the same way, is the root, and no ENVIRONMENT_MODIFICATION changes
# it. And every test but the temp_leak fixture's setup and cleanup requires that fixture: a
# FIXTURES_REQUIRED set later with set_tests_properties replaces the one
# sak_give_test_temp_folder appended. Called when the top-level directory ends
# (sak_use_test_temp_root).
function(sak_check_test_temp_folders)
    get_property(root GLOBAL PROPERTY SAK_TEST_TEMP_ROOT_IN_USE)
    file(TO_NATIVE_PATH "${root}" native_shown)
    file(TO_NATIVE_PATH "${root}/" native_root)
    set(directories "${CMAKE_SOURCE_DIR}")
    set(count 0)
    set(uncovered "")
    set(unstopped "")
    set(checked 0)
    set(setups "")
    set(cleanups "")
    set(unrequired "")
    while(directories)
        list(POP_FRONT directories directory)
        get_property(below DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
        list(APPEND directories ${below})
        get_property(tests DIRECTORY "${directory}" PROPERTY TESTS)
        foreach(test IN LISTS tests)
            math(EXPR count "${count} + 1")
            get_test_property(${test} ENVIRONMENT DIRECTORY "${directory}" environment)
            set(tmp "")
            set(temp "")
            set(ceiling "")
            foreach(entry IN LISTS environment)
                if(entry MATCHES "^TMP=(.*)$")
                    set(tmp "${CMAKE_MATCH_1}")
                elseif(entry MATCHES "^TEMP=(.*)$")
                    set(temp "${CMAKE_MATCH_1}")
                elseif(entry MATCHES "^GIT_CEILING_DIRECTORIES=(.*)$")
                    set(ceiling "${CMAKE_MATCH_1}")
                endif()
            endforeach()
            get_test_property(${test} ENVIRONMENT_MODIFICATION DIRECTORY "${directory}" changes)
            set(changed FALSE)
            set(ceiling_changed FALSE)
            foreach(entry IN LISTS changes)
                if(entry MATCHES "^(TMP|TEMP)=")
                    set(changed TRUE)
                elseif(entry MATCHES "^GIT_CEILING_DIRECTORIES=")
                    set(ceiling_changed TRUE)
                endif()
            endforeach()
            if(ceiling_changed OR NOT ceiling STREQUAL native_shown)
                list(APPEND unstopped "${test}")
            endif()
            string(FIND "${tmp}" "${native_root}" at)
            file(TO_CMAKE_PATH "${tmp}" marker)
            set(named "")
            if(at EQUAL 0 AND EXISTS "${marker}/_test.txt")
                file(STRINGS "${marker}/_test.txt" named LIMIT_COUNT 1)
            endif()
            if(changed OR NOT tmp STREQUAL temp OR NOT named STREQUAL test)
                list(APPEND uncovered "${test}")
            endif()
            get_test_property(${test} FIXTURES_SETUP DIRECTORY "${directory}" sets_up)
            get_test_property(${test} FIXTURES_CLEANUP DIRECTORY "${directory}" cleans_up)
            get_test_property(${test} FIXTURES_REQUIRED DIRECTORY "${directory}" requires)
            if("temp_leak" IN_LIST sets_up)
                list(APPEND setups "${test}")
            elseif("temp_leak" IN_LIST cleans_up)
                list(APPEND cleanups "${test}")
            elseif("temp_leak" IN_LIST requires)
                math(EXPR checked "${checked} + 1")
            else()
                list(APPEND unrequired "${test}")
            endif()
        endforeach()
    endwhile()
    if(uncovered)
        list(JOIN uncovered ", " uncovered_text)
        message(FATAL_ERROR "These tests have no TMP and TEMP folder of their own under "
                            "${native_shown}, so they would write to the user's %TEMP%: "
                            "${uncovered_text}")
    endif()
    if(unstopped)
        list(JOIN unstopped ", " unstopped_text)
        message(FATAL_ERROR "These tests do not have GIT_CEILING_DIRECTORIES set to "
                            "${native_shown}, so git run in their temporary folder would find "
                            "the checkout around the build: ${unstopped_text}")
    endif()
    if(unrequired)
        list(JOIN unrequired ", " unrequired_text)
        message(FATAL_ERROR "These tests do not require the temp_leak fixture, so nothing would "
                            "find what they leave in their temporary folder: ${unrequired_text}")
    endif()
    message(STATUS "Test temporary folders: ${count} tests in all directories, each with TMP and "
                   "TEMP in its own folder under ${native_shown}, where git stops looking")
    list(JOIN setups ", " setups_text)
    list(JOIN cleanups ", " cleanups_text)
    message(STATUS "Test temporary leaks: ${checked} tests require the temp_leak fixture, "
                   "set up by ${setups_text} and cleaned up by ${cleanups_text}")
endfunction()
