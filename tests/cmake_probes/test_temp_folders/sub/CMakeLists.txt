# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# The probe's subdirectory (../CMakeLists.txt): its test is given a folder unless the case is
# subdirectory_refused.

add_test(NAME probe_sub COMMAND "${CMAKE_COMMAND}" -E true)
if(NOT SAK_PROBE_CASE STREQUAL "subdirectory_refused")
    sak_give_test_temp_folder(probe_sub "${probe_root}" 2)
endif()
