# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# How a module takes the web host's glue (cmake/SakWebHost.cmake), configured with stand-ins for
# the two DLLs (imported targets: nothing is built). tests/CMakeLists.txt runs one case per test
# (SAK_PROBE_CASE) and reads the output:
#
#   static_library_refused     sak_link_web_host on a static library fails configure
#   private_interface_refused  a static library that links sak_web_host_delayload PRIVATE fails
#   other_runtime_refused      a program on the static C runtime, through a library, fails
#   accepted                   a program and a DLL by sak_link_web_host, a static library PUBLIC
#                              and a program through it pass the tree-wide check
#
# No language is enabled, so no compiler is looked for; every case ends its own configure (a
# refusal, or the accepted marker), so nothing is generated.

cmake_minimum_required(VERSION 3.28)
project(sak_web_host_link_probe LANGUAGES NONE)

if(NOT SAK_SOURCE_DIR OR NOT SAK_PROBE_CASE)
    message(FATAL_ERROR "Pass -DSAK_SOURCE_DIR=<S.A.K. source> and -DSAK_PROBE_CASE=<case>.")
endif()
list(APPEND CMAKE_MODULE_PATH "${SAK_SOURCE_DIR}/cmake")
include(SakWebHost)

# One runtime for the whole probe, the DLL form (/MD), as the web host requires of the product.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
foreach(stand_in IN ITEMS sak_web_host_policy sak_web_host)
    add_library(${stand_in} SHARED IMPORTED)
endforeach()
add_library(sak_web_host_loader STATIC IMPORTED)
sak_add_web_host_delayload()

if(SAK_PROBE_CASE STREQUAL "static_library_refused")
    add_library(probe_static STATIC)
    sak_link_web_host(probe_static)
elseif(SAK_PROBE_CASE STREQUAL "private_interface_refused")
    add_library(probe_private STATIC)
    target_link_libraries(probe_private PRIVATE sak_web_host_delayload)
    add_executable(probe_private_exe)
    target_link_libraries(probe_private_exe PRIVATE probe_private)
elseif(SAK_PROBE_CASE STREQUAL "other_runtime_refused")
    add_library(probe_runtime_library STATIC)
    target_link_libraries(probe_runtime_library PUBLIC sak_web_host_delayload)
    add_executable(probe_runtime_exe)
    set_target_properties(probe_runtime_exe PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_link_libraries(probe_runtime_exe PRIVATE probe_runtime_library)
elseif(SAK_PROBE_CASE STREQUAL "accepted")
    add_executable(probe_program)
    sak_link_web_host(probe_program)
    add_library(probe_dll SHARED)
    sak_link_web_host(probe_dll)
    add_library(probe_views STATIC)
    target_link_libraries(probe_views PUBLIC sak_web_host_delayload)
    add_executable(probe_views_program)
    target_link_libraries(probe_views_program PRIVATE probe_views)
else()
    message(FATAL_ERROR "Unknown SAK_PROBE_CASE '${SAK_PROBE_CASE}'.")
endif()

# After the tree-wide check (deferred first, by sak_add_web_host_delayload): stop before generate.
function(_sak_probe_end)
    message(FATAL_ERROR "SAK_WEB_HOST_LINK_PROBE_ACCEPTED (case ${SAK_PROBE_CASE})")
endfunction()
cmake_language(DEFER CALL _sak_probe_end)
