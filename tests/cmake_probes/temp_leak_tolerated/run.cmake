# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# test_temp_leak_tolerated (tests/CMakeLists.txt): the temp_leak fixture's reset and check
# (cmake/temp_leak.cmake) on a probe root of its own under the test output folder, never the
# build's own SAK_TEST_TEMP_ROOT:
#
#   1. Two test folders, 000 (probe_a) and 001 (probe_b), with their markers. 000 holds old.txt;
#      001 holds kept/held.txt, which this account may not delete: a DENY ACE for its own SID on
#      held.txt (delete) and on kept (delete, delete child), as a file another program holds open
#      or a folder only an administrator may remove would be.
#   2. The reset deletes old.txt, says it could not delete 001\kept, keeps the markers and still
#      exits 0. Its stamp lists what is left, every path: 001/kept and 001/kept/held.txt.
#   3. The check passes: what the reset could not delete is not counted.
#   4. A new file inside the folder that survived, 001/kept/new.txt: the check fails, naming
#      probe_b and new.txt, and not held.txt.
#
# Last, whatever happened, the DENY ACEs are removed and the probe root deleted. Prints
# SAK_TEMP_LEAK_TOLERATED_OK when every step held, else SAK_TEMP_LEAK_TOLERATED_FAILED and why.

cmake_minimum_required(VERSION 3.28)

if(NOT SAK_SOURCE_DIR OR NOT IS_ABSOLUTE "${SAK_PROBE_ROOT}")
    message(FATAL_ERROR "SAK_TEMP_LEAK_TOLERATED_FAILED: pass -DSAK_SOURCE_DIR=<S.A.K. source> "
                        "and -DSAK_PROBE_ROOT=<a folder of its own, absolute>.")
endif()
set(script "${SAK_SOURCE_DIR}/cmake/temp_leak.cmake")
set(root "${SAK_PROBE_ROOT}/tt")
set(kept "${root}/001/kept")
file(TO_NATIVE_PATH "${kept}" kept_native)
file(TO_NATIVE_PATH "${kept}/held.txt" held_native)
file(TO_NATIVE_PATH "${kept}/new.txt" new_native)

execute_process(COMMAND whoami /user /fo csv /nh
                RESULT_VARIABLE who_result OUTPUT_VARIABLE who ERROR_VARIABLE who)
string(REGEX MATCH "S-1-[0-9-]+" sid "${who}")
if(NOT who_result EQUAL 0 OR NOT sid)
    message(FATAL_ERROR "SAK_TEMP_LEAK_TOLERATED_FAILED: whoami /user gave no SID "
                        "(${who_result}): ${who}")
endif()

# The DENY ACEs off again (the owner may always change the permissions), so the root can go.
function(sak_probe_unlock)
    if(EXISTS "${kept}")
        execute_process(COMMAND icacls "${kept_native}" /reset /T /C /Q
                        RESULT_VARIABLE ignored OUTPUT_QUIET ERROR_QUIET)
    endif()
endfunction()

function(sak_probe_step step out_result out_text)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DSAK_TEMP_LEAK_STEP=${step}"
                            "-DSAK_TEMP_LEAK_ROOT=${root}" -P "${script}"
                    RESULT_VARIABLE result OUTPUT_VARIABLE text ERROR_VARIABLE text)
    message(STATUS "temp_leak_${step} on the probe root exited ${result}:\n${text}")
    set(${out_result} "${result}" PARENT_SCOPE)
    set(${out_text} "${text}" PARENT_SCOPE)
endfunction()

# 1. A root left by an earlier run goes first.
sak_probe_unlock()
file(REMOVE_RECURSE "${SAK_PROBE_ROOT}")
file(MAKE_DIRECTORY "${root}/000" "${kept}")
file(WRITE "${root}/000/_test.txt" "probe_a\n")
file(WRITE "${root}/001/_test.txt" "probe_b\n")
file(WRITE "${root}/000/old.txt" "old\n")
file(WRITE "${kept}/held.txt" "held\n")
set(failures "")
execute_process(COMMAND icacls "${held_native}" /deny "*${sid}:(DE)"
                RESULT_VARIABLE deny_held OUTPUT_VARIABLE said ERROR_VARIABLE said)
execute_process(COMMAND icacls "${kept_native}" /deny "*${sid}:(DE,DC)"
                RESULT_VARIABLE deny_kept OUTPUT_VARIABLE said ERROR_VARIABLE said)
if(NOT deny_held EQUAL 0 OR NOT deny_kept EQUAL 0)
    string(STRIP "${said}" said)
    set(failure "icacls could not deny deleting held.txt (${deny_held}) or kept (${deny_kept})")
    list(APPEND failures "${failure}: ${said}")
endif()

# 2. The reset.
sak_probe_step(reset reset_result reset_text)
if(NOT reset_result EQUAL 0)
    list(APPEND failures "the reset exited ${reset_result}, not 0")
endif()
string(FIND "${reset_text}" "temp_leak_reset: could not delete ${kept_native} " at)
if(at EQUAL -1)
    list(APPEND failures "the reset did not say it could not delete ${kept_native}")
endif()
if(EXISTS "${root}/000/old.txt")
    list(APPEND failures "the reset left 000\\old.txt")
endif()
if(NOT EXISTS "${kept}/held.txt")
    list(APPEND failures "held.txt was deleted after all, so the DENY ACEs proved nothing")
endif()
if(NOT EXISTS "${root}/000/_test.txt" OR NOT EXISTS "${root}/001/_test.txt")
    list(APPEND failures "the reset deleted a marker")
endif()
set(stamped "")
if(EXISTS "${root}/_reset.txt")
    file(READ "${root}/_reset.txt" stamped)
    string(REPLACE "\n" ";" stamped "${stamped}")
endif()
foreach(expected IN ITEMS "001/kept" "001/kept/held.txt")
    if(NOT expected IN_LIST stamped)
        list(APPEND failures "the stamp does not list ${expected}")
    endif()
endforeach()

# 3. The check, with nothing new.
sak_probe_step(check check_result check_text)
if(NOT check_result EQUAL 0)
    list(APPEND failures "with nothing made since the reset, the check exited ${check_result}")
endif()

# 4. A new file inside the folder the reset could not delete.
file(WRITE "${kept}/new.txt" "new\n")
sak_probe_step(check leak_result leak_text)
if(leak_result EQUAL 0)
    list(APPEND failures "the check passed with new.txt made after the reset")
endif()
string(FIND "${leak_text}" "temp_leak_check: probe_b left ${new_native}" at)
if(at EQUAL -1)
    list(APPEND failures "the check did not say probe_b left ${new_native}")
endif()
string(FIND "${leak_text}" "left ${held_native}" at)
if(NOT at EQUAL -1)
    list(APPEND failures "the check counted held.txt, which was there before the reset")
endif()

sak_probe_unlock()
file(REMOVE_RECURSE "${SAK_PROBE_ROOT}")
if(failures)
    foreach(failure IN LISTS failures)
        message(STATUS "temp_leak_tolerated: ${failure}")
    endforeach()
    message(FATAL_ERROR "SAK_TEMP_LEAK_TOLERATED_FAILED")
endif()
message(STATUS "SAK_TEMP_LEAK_TOLERATED_OK: the reset left what it could not delete and passed, "
               "and the check counted only what was made after it")
