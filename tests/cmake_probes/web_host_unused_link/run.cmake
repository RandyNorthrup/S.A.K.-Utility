# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Configures and builds this folder's probe project (stand-ins for the glue, the policy DLL and the
# loader; a static library of views that links sak_web_host_delayload PUBLIC) and reads the output.
#
#   PROBE_STEP unused (the default), test_web_host_link_unused_program: a program that links the
#     views and makes no view, and one that does, build with no LNK4199 (linker warnings as errors).
#   PROBE_STEP data, test_web_host_link_data_import: a program that imports DATA from the glue
#     through the views fails to link with LNK1194 (a delay load takes no data import), and one that
#     imports the glue normally (sak_web_host_import_normally, as the page suites do) links.
#
#   Either step leaves the test's temporary folder as it found it (../probe_temp.cmake): anything
#     new fails it with SAK_PROBE_TEMP_LEFT before its OK line. MSBUILDDISABLENODEREUSE=1: no
#     MSBuild node outlives the probe.
#
#   cmake -DSAK_SOURCE_DIR=<S.A.K. source> -DPROBE_BINARY_DIR=<scratch> -DPROBE_GENERATOR=<generator>
#         [-DPROBE_PLATFORM=<platform>] [-DPROBE_STEP=unused|data] -P run.cmake

include("${CMAKE_CURRENT_LIST_DIR}/../probe_temp.cmake")

if(NOT PROBE_STEP)
    set(PROBE_STEP unused)
endif()
if(PROBE_STEP STREQUAL "unused")
    set(failed "SAK_WEB_HOST_UNUSED_LINK_FAILED")
elseif(PROBE_STEP STREQUAL "data")
    set(failed "SAK_WEB_HOST_DATA_IMPORT_FAILED")
else()
    message(FATAL_ERROR "SAK_WEB_HOST_UNUSED_LINK_FAILED: PROBE_STEP is unused or data, not '${PROBE_STEP}'")
endif()
foreach(required IN ITEMS SAK_SOURCE_DIR PROBE_BINARY_DIR PROBE_GENERATOR)
    if(NOT ${required})
        message(FATAL_ERROR "${failed}: pass -D${required}=...")
    endif()
endforeach()
set(platform_arguments "")
if(PROBE_PLATFORM)
    set(platform_arguments -A "${PROBE_PLATFORM}")
endif()
set(ENV{MSBUILDDISABLENODEREUSE} 1)
sak_probe_temp_listing(temp_before)
execute_process(
    COMMAND "${CMAKE_COMMAND}" --fresh -S "${CMAKE_CURRENT_LIST_DIR}" -B "${PROBE_BINARY_DIR}"
            -G "${PROBE_GENERATOR}" ${platform_arguments} "-DSAK_SOURCE_DIR=${SAK_SOURCE_DIR}"
    RESULT_VARIABLE configured OUTPUT_VARIABLE configure_output ERROR_VARIABLE configure_output)
if(NOT configured EQUAL 0)
    message(FATAL_ERROR "${failed}: configure exit ${configured}\n${configure_output}")
endif()

if(PROBE_STEP STREQUAL "unused")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${PROBE_BINARY_DIR}" --config Release
        RESULT_VARIABLE built OUTPUT_VARIABLE build_output ERROR_VARIABLE build_output)
    message("${build_output}")
    if(build_output MATCHES "LNK4199")
        message(FATAL_ERROR "${failed}: the linker warned that /DELAYLOAD found no import (LNK4199) "
                            "for a program that makes no view")
    endif()
    if(NOT built EQUAL 0)
        message(FATAL_ERROR "${failed}: build exit ${built}")
    endif()
    sak_probe_temp_check("${temp_before}")
    message("SAK_WEB_HOST_UNUSED_LINK_OK")
    return()
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${PROBE_BINARY_DIR}" --config Release --target probe_data_delayloaded
    RESULT_VARIABLE delayed OUTPUT_VARIABLE delayed_output ERROR_VARIABLE delayed_output)
message("${delayed_output}")
if(delayed EQUAL 0 OR NOT delayed_output MATCHES "LNK1194")
    message(FATAL_ERROR "${failed}: a data import through the delay load did not fail with LNK1194 "
                        "(build exit ${delayed}): the guard that keeps page suites off it is gone")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${PROBE_BINARY_DIR}" --config Release --target test_probe_data_normal
    RESULT_VARIABLE normal OUTPUT_VARIABLE normal_output ERROR_VARIABLE normal_output)
message("${normal_output}")
if(NOT normal EQUAL 0)
    message(FATAL_ERROR "${failed}: a program that imports the glue normally did not link "
                        "(build exit ${normal})")
endif()
sak_probe_temp_check("${temp_before}")
message("SAK_WEB_HOST_DATA_IMPORT_OK")
