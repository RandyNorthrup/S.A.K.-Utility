# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Verify the vendored shared browser-control extension (browser/shared-extension) against its lock
# (browser/shared-extension.lock.json) and, given a destination, stage it there as the release's
# browser-extension folder -- the unpacked build a technician can load by hand when Chrome cannot
# install the store copy.
#
# The build fails on any difference: a file the lock names that is missing, a file the lock does
# not name, a SHA-256 that is not the lock's, or anything that looks like a private key. The staged
# copy is checked again after the copy, so what ships is what was verified.
#
#   cmake -DSAK_SHARED_EXTENSION_DIR=<dir> -DSAK_SHARED_EXTENSION_LOCK=<lock.json>
#         [-DSAK_SHARED_EXTENSION_DESTINATION=<absolute dir>] -P verify_shared_extension.cmake

foreach(_sak_required SAK_SHARED_EXTENSION_DIR SAK_SHARED_EXTENSION_LOCK)
    if(NOT DEFINED ${_sak_required} OR "${${_sak_required}}" STREQUAL "")
        message(FATAL_ERROR "${_sak_required} is required")
    endif()
endforeach()
if(NOT IS_DIRECTORY "${SAK_SHARED_EXTENSION_DIR}")
    message(FATAL_ERROR "The shared extension folder does not exist: ${SAK_SHARED_EXTENSION_DIR}")
endif()
if(NOT EXISTS "${SAK_SHARED_EXTENSION_LOCK}")
    message(FATAL_ERROR "The shared extension lock does not exist: ${SAK_SHARED_EXTENSION_LOCK}")
endif()

file(READ "${SAK_SHARED_EXTENSION_LOCK}" _sak_lock)
string(JSON _sak_file_count ERROR_VARIABLE _sak_json_error LENGTH "${_sak_lock}" files)
if(_sak_json_error OR _sak_file_count LESS 1)
    message(FATAL_ERROR "The shared extension lock names no files: ${SAK_SHARED_EXTENSION_LOCK}")
endif()
math(EXPR _sak_last "${_sak_file_count} - 1")
set(_sak_locked_names "")
foreach(_sak_index RANGE ${_sak_last})
    string(JSON _sak_name MEMBER "${_sak_lock}" files ${_sak_index})
    string(JSON _sak_hash GET "${_sak_lock}" files "${_sak_name}")
    list(APPEND _sak_locked_names "${_sak_name}")
    set("_sak_hash_${_sak_name}" "${_sak_hash}")
endforeach()

# Checks one folder against the lock; fails the build on the first difference.
function(sak_check_shared_extension_folder folder)
    file(GLOB_RECURSE _present RELATIVE "${folder}" LIST_DIRECTORIES false "${folder}/*")
    foreach(_name IN LISTS _present)
        if(_name MATCHES "\\.(pem|key|p12|pfx)$")
            message(FATAL_ERROR "A private-key-looking file is in the shared extension: ${folder}/${_name}")
        endif()
        if(NOT _name IN_LIST _sak_locked_names)
            message(FATAL_ERROR "The shared extension holds a file its lock does not name: ${folder}/${_name}")
        endif()
    endforeach()
    foreach(_name IN LISTS _sak_locked_names)
        if(NOT EXISTS "${folder}/${_name}")
            message(FATAL_ERROR "The shared extension is missing ${_name} (${folder})")
        endif()
        file(SHA256 "${folder}/${_name}" _actual)
        if(NOT _actual STREQUAL "${_sak_hash_${_name}}")
            message(FATAL_ERROR
                "The shared extension's ${_name} is not the locked build "
                "(${_actual}, locked ${_sak_hash_${_name}}). Re-vendor it with "
                "browser/vendor-shared-extension.ps1 rather than editing it.")
        endif()
    endforeach()
endfunction()

sak_check_shared_extension_folder("${SAK_SHARED_EXTENSION_DIR}")

if(DEFINED SAK_SHARED_EXTENSION_DESTINATION AND NOT "${SAK_SHARED_EXTENSION_DESTINATION}" STREQUAL "")
    if(NOT IS_ABSOLUTE "${SAK_SHARED_EXTENSION_DESTINATION}")
        message(FATAL_ERROR
            "SAK_SHARED_EXTENSION_DESTINATION must be an absolute path: ${SAK_SHARED_EXTENSION_DESTINATION}")
    endif()
    get_filename_component(_sak_dest "${SAK_SHARED_EXTENSION_DESTINATION}" ABSOLUTE)
    get_filename_component(_sak_dest_name "${_sak_dest}" NAME)
    # The destination is deleted before the copy, so a file a previous build staged and the lock
    # no longer names cannot linger. Only a folder named browser-extension is ever deleted.
    if(NOT _sak_dest_name STREQUAL "browser-extension")
        message(FATAL_ERROR "The staged extension folder must be named browser-extension: ${_sak_dest}")
    endif()
    file(REMOVE_RECURSE "${_sak_dest}")
    file(MAKE_DIRECTORY "${_sak_dest}")
    foreach(_name IN LISTS _sak_locked_names)
        get_filename_component(_sub "${_name}" DIRECTORY)
        file(MAKE_DIRECTORY "${_sak_dest}/${_sub}")
        file(COPY_FILE "${SAK_SHARED_EXTENSION_DIR}/${_name}" "${_sak_dest}/${_name}")
    endforeach()
    sak_check_shared_extension_folder("${_sak_dest}")
    message(STATUS "Staged the shared browser extension (${_sak_file_count} files) to ${_sak_dest}")
endif()
