# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# What a probe leaves in its temporary folder. Under CTest each test has a TMP and TEMP folder of
# its own (cmake/SakTestTempFolders.cmake). A probe that configures or builds with the Visual Studio
# generator runs MSBuild, and MSBuild makes an MSBuildTemp folder there and leaves it, empty.
#
#   sak_probe_temp_listing(<variable>)  before the probe starts: every entry of the folders TMP and
#                                       TEMP name, hidden ones included.
#   sak_probe_temp_check(<listing>)     once the probe is done: removes MSBuildTemp if it is new and
#                                       empty, then fails on every entry the listing does not hold.
#
# Each failure is "SAK_PROBE_TEMP_LEFT: ...", which the probe's test has as a
# FAIL_REGULAR_EXPRESSION, so it fails the test even when the probe's own output passed it. A folder
# that cannot be listed fails the same way: what is left there cannot be seen.

function(_sak_probe_temp_folders out)
    set(folders "")
    foreach(variable IN ITEMS TMP TEMP)
        if(NOT "$ENV{${variable}}" STREQUAL "")
            file(TO_CMAKE_PATH "$ENV{${variable}}" folder)
            # A glob character or a list separator would make the listing wrong, not fail it.
            if(folder MATCHES "[*?;[]" OR folder MATCHES "\\]")
                message(FATAL_ERROR "SAK_PROBE_TEMP_LEFT: ${variable} '${folder}' cannot be listed")
            endif()
            if(NOT IS_DIRECTORY "${folder}")
                message(FATAL_ERROR "SAK_PROBE_TEMP_LEFT: ${variable} '${folder}' is not a folder")
            endif()
            list(APPEND folders "${folder}")
        endif()
    endforeach()
    list(LENGTH folders count)
    if(count EQUAL 0)
        message(FATAL_ERROR "SAK_PROBE_TEMP_LEFT: neither TMP nor TEMP is set")
    endif()
    list(REMOVE_DUPLICATES folders)
    set(${out} "${folders}" PARENT_SCOPE)
endfunction()

function(sak_probe_temp_listing out)
    _sak_probe_temp_folders(folders)
    set(entries "")
    foreach(folder IN LISTS folders)
        file(GLOB found LIST_DIRECTORIES true "${folder}/*")
        list(APPEND entries ${found})
    endforeach()
    set(${out} "${entries}" PARENT_SCOPE)
endfunction()

function(sak_probe_temp_check listing)
    sak_probe_temp_listing(now)
    set(left "")
    foreach(entry IN LISTS now)
        list(FIND listing "${entry}" found_at)
        if(NOT found_at EQUAL -1)
            continue()
        endif()
        get_filename_component(name "${entry}" NAME)
        if(name STREQUAL "MSBuildTemp" AND IS_DIRECTORY "${entry}" AND NOT IS_SYMLINK "${entry}")
            file(GLOB inside LIST_DIRECTORIES true "${entry}/*")
            list(LENGTH inside count)
            if(count EQUAL 0)
                file(REMOVE_RECURSE "${entry}")
            endif()
        endif()
        if(EXISTS "${entry}" OR IS_SYMLINK "${entry}")
            list(APPEND left "${entry}")
        endif()
    endforeach()
    list(LENGTH left count)
    if(count GREATER 0)
        list(JOIN left ", " names)
        message(FATAL_ERROR "SAK_PROBE_TEMP_LEFT: ${names}")
    endif()
endfunction()
