# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# The temp_leak fixture's two tests (cmake/SakTestTempFolders.cmake, sak_add_temp_leak_tests). The
# root is SAK_TEST_TEMP_ROOT: one folder per test, NNN, holding a _test.txt that names it. Every
# folder directly under the root is taken for a test's folder, marker or not, and kept.
#
#   cmake -DSAK_TEMP_LEAK_STEP=reset -DSAK_TEMP_LEAK_ROOT=<root> -P temp_leak.cmake
#       temp_leak_reset, the setup, before every test that requires the fixture: deletes
#       everything in the tests' folders but the markers, and any file directly under <root>.
#       What it cannot delete (a file another program holds open, a folder only an administrator
#       may remove) it names, leaves where it is and still passes. Then it writes the stamp,
#       <root>/_reset.txt, listing everything left in the tests' folders but the markers.
#
#   cmake -DSAK_TEMP_LEAK_STEP=check -DSAK_TEMP_LEAK_ROOT=<root> -P temp_leak.cmake
#       temp_leak_check, the cleanup, after the last of them: fails if anything under <root> is
#       neither a test's folder, a marker, the stamp nor listed in the stamp, which is to say made
#       after the reset, and names each test and the first path of each thing it left. It deletes
#       nothing: what a test left stays for whoever looks into it, and the next reset clears it.
#
# Neither follows a link: a link a test left is one entry, wherever it points. A folder this
# account cannot list is not looked into.

cmake_minimum_required(VERSION 3.28)

if(NOT SAK_TEMP_LEAK_STEP MATCHES "^(reset|check)$" OR NOT IS_ABSOLUTE "${SAK_TEMP_LEAK_ROOT}")
    message(FATAL_ERROR "Pass -DSAK_TEMP_LEAK_STEP=reset or check and "
                        "-DSAK_TEMP_LEAK_ROOT=<the test temporary folder root, absolute>.")
endif()
set(root "${SAK_TEMP_LEAK_ROOT}")
file(TO_NATIVE_PATH "${root}" root_shown)
if(NOT IS_DIRECTORY "${root}")
    message(FATAL_ERROR "temp_leak_${SAK_TEMP_LEAK_STEP}: ${root_shown} is not a folder; "
                        "configure makes it, with every test's folder (SAK_TEST_TEMP_ROOT)")
endif()
set(stamp "${root}/_reset.txt")

# A test's folder: a folder directly under the root, not a link.
function(sak_temp_leak_is_test_folder top out)
    if(NOT top MATCHES "/" AND IS_DIRECTORY "${root}/${top}" AND NOT IS_SYMLINK "${root}/${top}")
        set(${out} TRUE PARENT_SCOPE)
    else()
        set(${out} FALSE PARENT_SCOPE)
    endif()
endfunction()

# Everything under the root, relative to it, folders included: neither the stamp, a test's
# folder nor a marker in one.
function(sak_temp_leak_entries out)
    file(GLOB_RECURSE entries LIST_DIRECTORIES true RELATIVE "${root}" "${root}/*")
    set(kept "")
    foreach(entry IN LISTS entries)
        if(entry STREQUAL "_reset.txt" OR entry MATCHES "^[^/]+/_test[.]txt$")
            continue()
        endif()
        sak_temp_leak_is_test_folder("${entry}" is_folder)
        if(is_folder)
            continue()
        endif()
        list(APPEND kept "${entry}")
    endforeach()
    set(${out} "${kept}" PARENT_SCOPE)
endfunction()

if(SAK_TEMP_LEAK_STEP STREQUAL "reset")
    # Each entry directly in a test's folder but its marker, and any file directly under the root.
    file(GLOB tops LIST_DIRECTORIES true RELATIVE "${root}" "${root}/*")
    set(targets "")
    set(folders 0)
    foreach(top IN LISTS tops)
        if(top STREQUAL "_reset.txt")
            continue()
        endif()
        sak_temp_leak_is_test_folder("${top}" is_folder)
        if(is_folder)
            math(EXPR folders "${folders} + 1")
            file(GLOB inside LIST_DIRECTORIES true RELATIVE "${root}" "${root}/${top}/*")
            list(REMOVE_ITEM inside "${top}/_test.txt")
            list(APPEND targets ${inside})
        else()
            list(APPEND targets "${top}")
        endif()
    endforeach()
    set(failed 0)
    foreach(entry IN LISTS targets)
        execute_process(COMMAND "${CMAKE_COMMAND}" -E rm -rf -- "${root}/${entry}"
                        RESULT_VARIABLE result OUTPUT_VARIABLE said ERROR_VARIABLE said)
        if(NOT result EQUAL 0 OR EXISTS "${root}/${entry}" OR IS_SYMLINK "${root}/${entry}")
            math(EXPR failed "${failed} + 1")
            string(STRIP "${said}" said)
            file(TO_NATIVE_PATH "${root}/${entry}" shown)
            message(STATUS "temp_leak_reset: could not delete ${shown} (${result}): ${said}")
        endif()
    endforeach()
    sak_temp_leak_entries(left)
    list(LENGTH targets found)
    list(LENGTH left kept)
    list(JOIN left "\n" left_text)
    file(WRITE "${stamp}" "${left_text}\n")
    message(STATUS "temp_leak_reset: ${folders} test folders under ${root_shown}; ${found} entries "
                   "found, ${failed} of them could not be deleted; ${kept} entries left, listed in "
                   "_reset.txt, which temp_leak_check does not count")
    return()
endif()

if(NOT EXISTS "${stamp}")
    message(FATAL_ERROR "temp_leak_check: ${root_shown} has no _reset.txt, so temp_leak_reset "
                        "did not run before the tests, and what they made cannot be told from what "
                        "was there before")
endif()
file(READ "${stamp}" before)
string(REPLACE "\n" ";" before "${before}")
list(REMOVE_ITEM before "")
sak_temp_leak_entries(now)
set(made 0)
set(shown_under "")
set(leakers "")
foreach(entry IN LISTS now)
    if(entry IN_LIST before)
        continue()
    endif()
    math(EXPR made "${made} + 1")
    # Name each new thing once, by its topmost path: what is inside a new folder is counted only.
    set(inside_shown FALSE)
    foreach(shown IN LISTS shown_under)
        string(FIND "${entry}" "${shown}/" at)
        if(at EQUAL 0)
            set(inside_shown TRUE)
            break()
        endif()
    endforeach()
    if(inside_shown)
        continue()
    endif()
    list(APPEND shown_under "${entry}")
    string(REGEX MATCH "^[^/]+" top "${entry}")
    set(test "")
    if(NOT entry MATCHES "/")
        set(test "a test unknown (directly under the root)")
    elseif(EXISTS "${root}/${top}/_test.txt")
        file(STRINGS "${root}/${top}/_test.txt" test LIMIT_COUNT 1)
    endif()
    if(test STREQUAL "")
        set(test "the test of folder ${top}, whose _test.txt is gone")
    endif()
    list(APPEND leakers "${test}")
    file(TO_NATIVE_PATH "${root}/${entry}" shown)
    message(STATUS "temp_leak_check: ${test} left ${shown}")
endforeach()
if(made GREATER 0)
    list(REMOVE_DUPLICATES leakers)
    list(JOIN leakers ", " leakers_text)
    message(FATAL_ERROR "temp_leak_check: ${made} entries under ${root_shown} were made after "
                        "temp_leak_reset and are still there, left by: ${leakers_text}")
endif()
list(LENGTH before kept)
message(STATUS "temp_leak_check: nothing made since temp_leak_reset is left under ${root_shown} "
               "(${kept} entries from before it not counted)")
