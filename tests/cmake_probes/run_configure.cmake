# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Configures one case of a probe project as its test always has (cmake --fresh, the case's own
# build folder, the build's generator) and passes the output through untouched, so the test's
# PASS_REGULAR_EXPRESSION reads what it read before. Around the configure it keeps the test's
# temporary folder as it found it (probe_temp.cmake): anything new fails the test with
# SAK_PROBE_TEMP_LEFT. MSBUILDDISABLENODEREUSE=1: no MSBuild node outlives the configure.
#
#   cmake -DPROBE_SOURCE_DIR=<probe> -DPROBE_BINARY_DIR=<scratch> -DPROBE_GENERATOR=<generator>
#         -DSAK_SOURCE_DIR=<S.A.K. source> -DSAK_PROBE_CASE=<case> -P run_configure.cmake

include("${CMAKE_CURRENT_LIST_DIR}/probe_temp.cmake")
foreach(required IN ITEMS PROBE_SOURCE_DIR PROBE_BINARY_DIR PROBE_GENERATOR SAK_SOURCE_DIR
                          SAK_PROBE_CASE)
    if(NOT ${required})
        message(FATAL_ERROR "run_configure.cmake: pass -D${required}=...")
    endif()
endforeach()

set(ENV{MSBUILDDISABLENODEREUSE} 1)
sak_probe_temp_listing(temp_before)
# No output variable: the configure writes to this script's own output, as it wrote to the test's.
execute_process(
    COMMAND "${CMAKE_COMMAND}" --fresh -S "${PROBE_SOURCE_DIR}" -B "${PROBE_BINARY_DIR}"
            -G "${PROBE_GENERATOR}" "-DSAK_SOURCE_DIR=${SAK_SOURCE_DIR}"
            "-DSAK_PROBE_CASE=${SAK_PROBE_CASE}")
sak_probe_temp_check("${temp_before}")
