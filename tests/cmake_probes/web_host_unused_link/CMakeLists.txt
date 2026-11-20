# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# A program that links a library of views through sak_web_host_delayload (cmake/SakWebHost.cmake)
# but makes no view links cleanly: the INTERFACE form's /DELAYLOAD:sak_web_host.dll finds no import
# there, and that must not be a warning (LNK4199). Tiny stand-ins for the two DLLs and the loader;
# the linker treats warnings as errors, so LNK4199 would fail the build. A second program that does
# call into the glue through the library is built too, so the option still delay-loads where it
# matters. run.cmake configures and builds this project and reads the output.

cmake_minimum_required(VERSION 3.28)
project(sak_web_host_unused_link_probe LANGUAGES CXX)

if(NOT SAK_SOURCE_DIR)
    message(FATAL_ERROR "Pass -DSAK_SOURCE_DIR=<S.A.K. source>.")
endif()
list(APPEND CMAKE_MODULE_PATH "${SAK_SOURCE_DIR}/cmake")
include(SakWebHost)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_link_options(/WX)

add_library(sak_web_host_policy SHARED probe_policy.cpp)
add_library(sak_web_host SHARED probe_glue.cpp)
add_library(sak_web_host_loader STATIC probe_loader.cpp)
sak_add_web_host_delayload()

# The library of views, as sak_gui takes the glue.
add_library(probe_views STATIC probe_views.cpp)
target_link_libraries(probe_views PUBLIC sak_web_host_delayload)

add_executable(probe_no_view probe_no_view.cpp)
target_link_libraries(probe_no_view PRIVATE probe_views)
add_executable(probe_view probe_view.cpp)
target_link_libraries(probe_view PRIVATE probe_views)

# run.cmake -DPROBE_STEP=data builds these by name: a program that imports data from the glue
# through the library of views fails to link (LNK1194), and one that imports the glue normally
# (sak_web_host_import_normally, as the page suites do) links.
add_executable(probe_data_delayloaded EXCLUDE_FROM_ALL probe_data.cpp)
target_link_libraries(probe_data_delayloaded PRIVATE probe_views)
add_executable(test_probe_data_normal EXCLUDE_FROM_ALL probe_data.cpp)
target_link_libraries(test_probe_data_normal PRIVATE probe_views)
sak_web_host_import_normally(test_probe_data_normal)
