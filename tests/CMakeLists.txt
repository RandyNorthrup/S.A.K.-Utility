# Copyright (c) 2025 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

# SAK Utility Test Suite
# Comprehensive testing configuration

cmake_minimum_required(VERSION 3.28)

# Enable testing
enable_testing()

# Find Qt Test module
find_package(Qt6 REQUIRED COMPONENTS Test Network Concurrent Widgets)

# Test output directory
set(TEST_OUTPUT_DIR "${CMAKE_BINARY_DIR}/test_results")
file(MAKE_DIRECTORY "${TEST_OUTPUT_DIR}")


# Put test executables next to sak_utility.exe so they share deployed DLLs.
# MSVC multi-config generators append the config name to RUNTIME_OUTPUT_DIRECTORY,
# which would put tests in build/Release/Release/ - away from the DLLs that
# windeployqt placed in build/Release/.  Using the config-specific property
# (RUNTIME_OUTPUT_DIRECTORY_RELEASE) avoids the extra subdirectory.
# SAK_MAIN_OUTPUT_DIR, SAK_DEBUG_OUTPUT_DIR and SAK_RELWITHDEBINFO_OUTPUT_DIR are set in the root
# CMakeLists.txt: the web host's DLLs are written to the same folders (sak_web_host_dll).
# A Debug build's tests sit beside its sak_utility.exe too (build/Debug), as the Release tests do:
# tests that start the elevated helper or load sak_script_types.dll find them beside themselves.
# In build/tests/Debug they did not, and the Debug+ASan nightly on 9170b149 failed
# test_elevation_hardening ("helper is missing") and test_script_types for it. Every test target
# here takes this unless it names its own Debug folder.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${SAK_DEBUG_OUTPUT_DIR}")

# A test that builds the main window or the AI panel takes the program's own Qt resources
# (SAK_PRODUCT_QRC_FILES, root CMakeLists.txt), so it sees the tabs as they ship and no suite's
# list drifts from the program's. scripts/check_test_registration.ps1 holds every such test to it.
function(sak_add_product_resources target)
    target_sources(${target} PRIVATE ${SAK_PRODUCT_QRC_FILES})
    set_target_properties(${target} PROPERTIES AUTORCC ON)
endfunction()
# RelWithDebInfo likewise: its tests sit beside that configuration's sak_utility.exe, which is
# build/RelWithDebInfo under a multi-config generator and the build folder itself under Ninja (the
# coverage tree). In build/tests/RelWithDebInfo a test that reads the tools bundle or loads
# sak_script_types.dll from beside itself failed: test_partition_manager_core's initTestCase
# found no tools/filesystem/manifest.json (2026-11-17), so the partition-safety mutation sweep
# could not run, and the coverage run had to leave out eight such tests.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${SAK_RELWITHDEBINFO_OUTPUT_DIR}")

# Product code a test exercises comes from the static product libraries declared in the root
# CMakeLists.txt (sak_foundation and the layers above it): a test target lists its own test
# sources, fixtures and fakes, and links the libraries. A library carries its own dependencies, so
# a new product source reaches every test that needs it without editing any test target. The
# source lists below are for the certification helpers only: they compile their production
# sources directly so the source fingerprint they embed binds every object they are built from.
# Two test targets also compile a file directly, deliberately: test_partition_manager_controller
# and test_partition_manager_panel build the controller (and the panel) with
# SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS, which adds members to those classes, so they cannot
# take the library's unhooked objects for them.
# Test-only seams in the partition/filesystem engine (the *ForTesting entry points, the
# generated-image readers, the raw-target predicate and the executor's broker observer) are
# compiled only under SAK_PARTITION_FS_TEST_HOOKS, so the product libraries -- and every shipped
# binary -- do not contain them. A test that drives one compiles the hooked file itself, with the
# definition. Each hook is a static function, so the hooked and product objects agree on every
# class layout, and the hooked object defines every symbol the library's would, so the library's
# copy is never pulled into that link.
set(SAK_PARTITION_FS_TEST_HOOK_SOURCES_APFS_WRITER
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_apfs_writer.cpp"
)
set(SAK_PARTITION_FS_TEST_HOOK_SOURCES
    ${SAK_PARTITION_FS_TEST_HOOK_SOURCES_APFS_WRITER}
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_apfs_file_system_reader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_apfs_import.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_ext_file_system_reader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_hfs_file_system_reader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_hfs_file_system_writer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/partition_executor.cpp"
)
# The same arrangement for the AI layer's test-only seams: compiled only under SAK_AI_TEST_HOOKS,
# into the tests that drive them, so sak_ai_core and sak_gui -- and every shipped binary -- carry
# none of them. Each hook is a static function, so hooked and product objects agree on every class
# layout and the hooked object replaces the library's copy in that link.
set(SAK_AI_HOOKED_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src/ai")
set(SAK_AI_PROVIDER_REGISTRY_TEST_HOOK_SOURCES
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_provider_registry.cpp"
)
set(SAK_AI_CONVERSATION_STORE_TEST_HOOK_SOURCES
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_conversation_store.cpp"
)
# The history backfill's before-record hook (aiSetBeforeHistoryFactsRecordHookForTesting).
set(SAK_AI_CHAT_HISTORY_FACTS_TEST_HOOK_SOURCES
    "${SAK_AI_HOOKED_SOURCE_DIR}/agent/ai_chat_history_facts.cpp"
)
set(SAK_AI_MCP_STDIO_SESSION_TEST_HOOK_SOURCES
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_mcp_stdio_session.cpp"
)
# The assistant panel's own seams (workflow wipe observer, approval-prompt hook) are in sak_gui;
# its dispatch test compiles the panel with them, plus the header so AUTOMOC sees the class.
set(SAK_AI_PANEL_TEST_HOOK_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/gui/ai_assistant_panel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/ai_assistant_panel.h"
)
# The same arrangement for sak_core's own test-only seams (SAK_CORE_TEST_HOOKS): ConfigManager's
# clear and reset, which the config suites use to hand each case a well-formed store and the
# product no longer offers, and the quick-action controller's broker factory, which lets a suite
# drive the elevated route with a broker that launches no helper. Each is a non-virtual or static
# member function, so hooked and product objects agree on the class layout and the hooked object
# replaces the library's copy in that link.
set(SAK_CORE_CONFIG_TEST_HOOK_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/config_manager.cpp"
)
# app_paths' mount-folder fault seam (setMountFolderFaultForTesting), for the config suite's cases
# that a mount folder which could not be recorded or read is removed again, or reported when it
# stays. Free functions only, so the hooked object replaces the library's copy in that link.
set(SAK_CORE_APP_PATHS_TEST_HOOK_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/app_paths.cpp"
)
# The read-only app actions' leftover-scan stand-in (setReadOnlyActionLeftoverScanForTesting), for the
# assistant panel's dispatch suite: the real scan walks the whole PC for about a minute.
set(SAK_CORE_READONLY_ACTIONS_TEST_HOOK_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/app_readonly_actions.cpp"
)
set(SAK_CORE_QUICK_ACTION_TEST_HOOK_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/quick_action_controller.cpp"
)
set(SAK_PROCESS_RUNNER_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/process_runner.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/process_runner.h"
    # Opens for the user go through the desktop shell when S.A.K. is elevated.
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/desktop_shell.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/desktop_shell.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/process_runner_containment.h"
    # ProcessRunner hands a run whose Job cleanup it cannot prove to this custody.
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/contained_process_quarantine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/contained_process_quarantine.h"
)
set(SAK_WINDOWS_PROCESS_JOB_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/core/windows_process_job.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/windows_process_job.h"
)

# windeployqt only analyses sak_utility.exe, which does not link Qt6::Test.
# Copy Qt6Test.dll so the test executables can actually load at runtime.
get_target_property(_qt_test_dll Qt6::Test IMPORTED_LOCATION_RELEASE)
if(NOT _qt_test_dll)
    get_target_property(_qt_test_dll Qt6::Test IMPORTED_LOCATION)
endif()
if(_qt_test_dll AND EXISTS "${_qt_test_dll}")
    file(COPY "${_qt_test_dll}" DESTINATION "${SAK_MAIN_OUTPUT_DIR}")
    message(STATUS "Deployed ${_qt_test_dll} -> ${SAK_MAIN_OUTPUT_DIR}")
else()
    message(FATAL_ERROR "Qt6Test.dll not found - tests cannot run without it")
endif()
# windeployqt deploys only qwindows.dll; the GUI suites run on the
# offscreen platform (QT_QPA_PLATFORM=offscreen) so no test window ever
# appears on the developer desktop. Deploy that plugin too. This must be
# loud on failure: the test environment forces the offscreen backend, so a
# missing plugin aborts every GUI suite at startup (0xC0000409) with no
# useful message.
get_target_property(_qt_core_dll Qt6::Core IMPORTED_LOCATION_RELEASE)
if(NOT _qt_core_dll)
    get_target_property(_qt_core_dll Qt6::Core IMPORTED_LOCATION)
endif()
set(_qt_offscreen "")
if(_qt_core_dll)
    get_filename_component(_qt_bin_dir "${_qt_core_dll}" DIRECTORY)
    foreach(_candidate qoffscreen.dll qoffscreend.dll)
        if(EXISTS "${_qt_bin_dir}/../plugins/platforms/${_candidate}")
            set(_qt_offscreen "${_qt_bin_dir}/../plugins/platforms/${_candidate}")
            break()
        endif()
    endforeach()
endif()
if(_qt_offscreen)
    file(COPY "${_qt_offscreen}"
         DESTINATION "${SAK_MAIN_OUTPUT_DIR}/platforms")
    message(STATUS "Deployed ${_qt_offscreen} for headless GUI tests")
else()
    message(FATAL_ERROR
        "qoffscreen.dll not found next to Qt6::Core - the GUI test suites "
        "force QT_QPA_PLATFORM=offscreen and would abort at startup")
endif()
# The same two for a Debug build, whose tests sit in build/Debug beside its program (see
# CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG above) and load Qt's Debug DLLs: Qt6Testd.dll, and
# qoffscreend.dll, since windeployqt deploys only qwindowsd.dll there and Qt looks for the platform
# plugin beside the program. A Qt without Debug DLLs cannot build Debug at all, so their absence
# is not an error here.
get_target_property(_qt_test_dll_debug Qt6::Test IMPORTED_LOCATION_DEBUG)
if(_qt_test_dll_debug AND EXISTS "${_qt_test_dll_debug}")
    file(COPY "${_qt_test_dll_debug}" DESTINATION "${SAK_DEBUG_OUTPUT_DIR}")
    message(STATUS "Deployed ${_qt_test_dll_debug} -> ${SAK_DEBUG_OUTPUT_DIR}")
endif()
if(_qt_bin_dir AND EXISTS "${_qt_bin_dir}/../plugins/platforms/qoffscreend.dll")
    file(COPY "${_qt_bin_dir}/../plugins/platforms/qoffscreend.dll"
         DESTINATION "${SAK_DEBUG_OUTPUT_DIR}/platforms")
    message(STATUS "Deployed qoffscreend.dll for headless Debug GUI tests")
endif()
# And for RelWithDebInfo, whose tests sit beside its program too (see
# CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO above) and load Qt's release DLLs: windeployqt puts
# Qt beside that program with qwindows.dll only, so Qt looks there for the offscreen plugin and
# Qt6Test.dll as well (testpc2, 2026-11-17: "Could not find the Qt platform plugin offscreen").
if(SAK_MULTI_CONFIG OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    file(COPY "${_qt_test_dll}" DESTINATION "${SAK_RELWITHDEBINFO_OUTPUT_DIR}")
    file(COPY "${_qt_offscreen}" DESTINATION "${SAK_RELWITHDEBINFO_OUTPUT_DIR}/platforms")
    message(STATUS "Deployed Qt6Test.dll and the offscreen plugin -> ${SAK_RELWITHDEBINFO_OUTPUT_DIR}")
endif()

# ============================================================================
# Unit Tests - Core Components
# ============================================================================

set(UNIT_TESTS
    test_windows_iso_downloader
    test_linux_iso_downloader
)

foreach(test_name ${UNIT_TESTS})
    # Find source files for test
    file(GLOB test_sources
        "${CMAKE_CURRENT_SOURCE_DIR}/unit/${test_name}.cpp"
    )

    if(test_sources)
        add_executable(${test_name} ${test_sources})

        set_target_properties(${test_name} PROPERTIES
            AUTOMOC ON
            RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
        )

        set(extra_unit_libs "")
        if(test_name STREQUAL "test_windows_iso_downloader"
            OR test_name STREQUAL "test_linux_iso_downloader")
            list(APPEND extra_unit_libs Qt6::Network)
        endif()

        # ISO downloader needs Qt Widgets
        if(test_name STREQUAL "test_windows_iso_downloader")
            list(APPEND extra_unit_libs Qt6::Widgets)
        endif()

        # Linux ISO downloader needs Qt Concurrent for checksum verification
        if(test_name STREQUAL "test_linux_iso_downloader")
            list(APPEND extra_unit_libs Qt6::Concurrent)
        endif()

        target_link_libraries(${test_name} PRIVATE
            sak_core
            sak_foundation
            Qt6::Core
            Qt6::Test
            ${extra_unit_libs}
            ${PLATFORM_LIBS}
        )

        target_include_directories(${test_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/../include
        )

        # With SAK_CORE_TEST_HOOKS: stand-ins for the network (the look-ups' web, served from the
        # recorded listings, and the download's transfer), so look-ups and downloads run offline.
        if(test_name STREQUAL "test_linux_iso_downloader")
            target_sources(${test_name} PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/linux_iso_downloader.cpp
            )
            target_compile_definitions(${test_name} PRIVATE
                SAK_CORE_TEST_HOOKS
                SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
            )
        endif()

        # Add to CTest
        add_test(NAME ${test_name}
                 COMMAND ${test_name}
                 -o "${TEST_OUTPUT_DIR}/${test_name}.txt,txt" -o -,txt
                 WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

        message(STATUS "Added unit test: ${test_name}")
    endif()
endforeach()

# The download library (v0.9.4): the OpenPGP verifier, the catalog, the release resolver against
# every vendor's recorded listing, the download pipeline with a fake transfer, the Ventoy writer's
# pure parts, and the Windows image servicer's. Offline, so product. test_image_catalog_live is
# built here and registered below as the freshness check.
add_executable(test_openpgp unit/test_openpgp.cpp)
set_target_properties(test_openpgp PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_openpgp PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_openpgp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_openpgp PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
)
add_test(NAME test_openpgp COMMAND test_openpgp
         -o "${TEST_OUTPUT_DIR}/test_openpgp.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

add_executable(test_image_catalog unit/test_image_catalog.cpp)
set_target_properties(test_image_catalog PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_catalog PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_image_catalog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_image_catalog PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
)
add_test(NAME test_image_catalog COMMAND test_image_catalog
         -o "${TEST_OUTPUT_DIR}/test_image_catalog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

add_executable(test_image_release_resolver unit/test_image_release_resolver.cpp)
set_target_properties(test_image_release_resolver PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_release_resolver PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_image_release_resolver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_image_release_resolver PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
)
add_test(NAME test_image_release_resolver COMMAND test_image_release_resolver
         -o "${TEST_OUTPUT_DIR}/test_image_release_resolver.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

add_executable(test_image_download_pipeline
    unit/test_image_download_pipeline.cpp
    support/bundled_aria2c.h
    support/loopback_http_server.h
)
set_target_properties(test_image_download_pipeline PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_download_pipeline PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_image_download_pipeline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_image_download_pipeline PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
    SAK_ARIA2C_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../tools/uup/aria2c.exe"
)
add_test(NAME test_image_download_pipeline COMMAND test_image_download_pipeline
         -o "${TEST_OUTPUT_DIR}/test_image_download_pipeline.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

add_executable(test_image_catalog_live unit/test_image_catalog_live.cpp)
set_target_properties(test_image_catalog_live PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_catalog_live PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_image_catalog_live PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_image_catalog_live PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
)

add_executable(test_ventoy_drive_writer
    unit/test_ventoy_drive_writer.cpp
    # With SAK_CORE_TEST_HOOKS: a whole run with stand-ins for the release lookup's web, the
    # package download, the data folder, the drive's volumes and its drive letter, so the suite
    # drives run() end to end with no network and no drive (Get-Disk and Ventoy2Disk.exe are
    # answered by the process fault injector).
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/ventoy_drive_writer.cpp
)
set_target_properties(test_ventoy_drive_writer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ventoy_drive_writer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_ventoy_drive_writer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_ventoy_drive_writer PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
    SAK_CORE_TEST_HOOKS
)
add_test(NAME test_ventoy_drive_writer COMMAND test_ventoy_drive_writer
         -o "${TEST_OUTPUT_DIR}/test_ventoy_drive_writer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

add_executable(test_windows_image_servicer unit/test_windows_image_servicer.cpp)
set_target_properties(test_windows_image_servicer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_image_servicer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_windows_image_servicer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(test_windows_image_servicer PRIVATE
    SAK_IMAGE_CATALOG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/image_catalog"
)
add_test(NAME test_windows_image_servicer COMMAND test_windows_image_servicer
         -o "${TEST_OUTPUT_DIR}/test_windows_image_servicer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# Every vendor, live: each listing read, each checksum and signature proved, each mirror asked for
# the image's first byte (test_image_catalog_live.cpp says what fails and what is only flagged).
# Network, so T4 (tooling-extended, the nightly) only; the report lands beside the test's output.
add_test(NAME test_image_catalog_freshness
         COMMAND test_image_catalog_live freshnessOfEveryImage_Network
                 -o "${TEST_OUTPUT_DIR}/test_image_catalog_freshness.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_image_catalog_freshness PROPERTIES
    ENVIRONMENT "SAK_RUN_IMAGE_CATALOG_FRESHNESS=1;QTEST_FUNCTION_TIMEOUT=1700000"
    TIMEOUT 1800)

# ============================================================================
# Unit Tests - Diagnostic & Benchmarking Panel
# ============================================================================

# test_worker_base - WorkerBase lifecycle, exception safety, cancellation
add_executable(test_worker_base
    unit/test_worker_base.cpp
)
set_target_properties(test_worker_base PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_worker_base PRIVATE
    sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_worker_base PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_worker_base COMMAND test_worker_base
         -o "${TEST_OUTPUT_DIR}/test_worker_base.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_worker_base")

# test_hosted_job_thread - a job in its own thread's event loop, waited for within a bound:
# reported, canceled, stopped by quitting its loop, or abandoned into ThreadCustody; the
# caller's callbacks are never entered after an abandoned wait
add_executable(test_hosted_job_thread
    unit/test_hosted_job_thread.cpp
)
set_target_properties(test_hosted_job_thread PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_hosted_job_thread PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_hosted_job_thread PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_hosted_job_thread COMMAND test_hosted_job_thread
         -o "${TEST_OUTPUT_DIR}/test_hosted_job_thread.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_hosted_job_thread")

# test_error_codes - to_string completeness
add_executable(test_error_codes
    unit/test_error_codes.cpp
)
set_target_properties(test_error_codes PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_error_codes PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_error_codes PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_error_codes COMMAND test_error_codes
         -o "${TEST_OUTPUT_DIR}/test_error_codes.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_error_codes")

# test_ai_model_list - the models the AI Assistant offers (owner decision D1, plan 4.5), which
# replaced test_ai_model_catalog's GPT-5.6-only rule: the live list joined with the capability
# records (OpenAI's tool-calling facts from the vendored models.dev snapshot and the preset), only
# models that call tools offered, the rest counted; the cached list in data/config, written without
# following a link (junction canary). Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_model_list
    unit/test_ai_model_list.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_list PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_list PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_model_list PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_list COMMAND test_ai_model_list
         -o "${TEST_OUTPUT_DIR}/test_ai_model_list.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_list PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_list")

# test_restore_point_manager - System Restore enablement (B5-10 fail-closed)
add_executable(test_restore_point_manager
    unit/test_restore_point_manager.cpp
)
set_target_properties(test_restore_point_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_restore_point_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_restore_point_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_restore_point_manager COMMAND test_restore_point_manager
         -o "${TEST_OUTPUT_DIR}/test_restore_point_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_restore_point_manager")

# test_diagnostic_types - struct defaults and value semantics
add_executable(test_diagnostic_types
    unit/test_diagnostic_types.cpp
)
set_target_properties(test_diagnostic_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_diagnostic_types PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_diagnostic_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_diagnostic_types COMMAND test_diagnostic_types
         -o "${TEST_OUTPUT_DIR}/test_diagnostic_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_diagnostic_types")

# Production runtime the app-driven external certification helper compiles directly (see the
# note at the top of this file); the core tests link the same code from the product libraries.
# No test substitute or test-only compile definition belongs in this source list.
set(SAK_PARTITION_CORE_RUNTIME_SOURCES
    ../src/core/file_recovery_engine.cpp
    ../src/core/apfs_crypto.cpp
    ../src/core/apfs_keybag.cpp
    ../src/core/bounded_inflate.cpp
    ../src/core/partition_apfs_file_system_reader.cpp
    ../src/core/partition_apfs_writer.cpp
    ../src/core/partition_ext_file_system_reader.cpp
    ../src/core/partition_hfs_file_system_reader.cpp
    ../src/core/partition_hfs_file_system_writer.cpp
    ../src/core/partition_raw_device_io.cpp
    ../src/core/partition_manager_types.cpp
    ../src/core/partition_file_system_detector.cpp
    ../src/core/partition_file_system_registry.cpp
    ../src/core/partition_file_system_tool_manifest.cpp
    ../src/core/partition_file_system_tool_runner.cpp
    ../src/core/storage_inventory_worker.cpp
    ../src/core/elevation_broker.cpp
    ../src/core/partition_safety_validator.cpp
    ../src/core/partition_script_builder.cpp
    ../src/core/volume_check_outcome.cpp
    ../src/core/partition_operation_requests.cpp
    ../src/core/partition_os_migration.cpp
    ../src/core/partition_os_migration_script.cpp
    ${SAK_PARTITION_SCRIPTS_CPP}
    ../src/core/partition_executor.cpp
    ../src/core/windows_continued_work.cpp
    ../src/core/partition_stop_cleanup.cpp
    ../src/core/partition_operation_planner.cpp
    ../src/core/partition_operation_queue.cpp
    ${SAK_PROCESS_RUNNER_SOURCES}
    ../src/core/logger.cpp
    ../src/core/log_file_sink.cpp
    ../src/core/no_follow_fs.cpp
    ../include/sak/partition_executor.h
    ../include/sak/partition_manager_types.h
    ../include/sak/partition_file_system_detector.h
    ../include/sak/partition_file_system_registry.h
    ../include/sak/partition_file_system_tool_manifest.h
    ../include/sak/partition_file_system_tool_runner.h
    ../include/sak/partition_apfs_file_system_reader.h
    ../include/sak/partition_apfs_writer.h
    ../include/sak/partition_ext_file_system_reader.h
    ../include/sak/partition_hfs_file_system_reader.h
    ../include/sak/partition_raw_device_io.h
    ../include/sak/elevation_broker.h
    ../include/sak/file_recovery_engine.h
    ../include/sak/storage_inventory_worker.h
    ../include/sak/partition_safety_validator.h
    ../include/sak/partition_script_builder.h
    ../include/sak/partition_operation_planner.h
    ../include/sak/partition_operation_queue.h
    ../include/sak/windows_continued_work.h
    ../include/sak/partition_stop_cleanup.h
)

# test_partition_manager_core - inventory parsing, safety, scripts, queue
add_executable(test_partition_manager_core
    unit/test_partition_manager_core.cpp
    support/junction_fixture.h
    # Hooked builds of the files whose test-only seams this suite drives (see the note at
    # SAK_PARTITION_FS_TEST_HOOK_SOURCES).
    ${SAK_PARTITION_FS_TEST_HOOK_SOURCES}
)
set_target_properties(test_partition_manager_core PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_partition_manager_core PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_partition_manager_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# A Release built without /GL, to save time, stopped at this file: its object passed the format's
# section limit (C1128). Debug is built without /GL too.
if(MSVC)
    target_compile_options(test_partition_manager_core PRIVATE /bigobj)
endif()
target_compile_definitions(test_partition_manager_core PRIVATE
    SAK_PARTITION_FS_TEST_HOOKS QT_NO_KEYWORDS
    SAK_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
add_test(NAME test_partition_manager_core COMMAND test_partition_manager_core
         -o "${TEST_OUTPUT_DIR}/test_partition_manager_core.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# It loads sak_script_types.dll, which sak_utility's post-build step puts beside the program.
add_dependencies(test_partition_manager_core sak_utility)
# Measured on testpc2: 401 s in T2 (r1), 424 s run alone with the machine 54-71% busy (r4; the
# longest function, inventoryScan_aSlowCallThatSaysItIsWaitingFinishes, 70 s by design), and over
# 600 s twice in T2 under that load. 1500 s is about 3.5x the loaded run alone. COST makes a
# parallel run start the longest test first instead of leaving it as the tail.
set_tests_properties(test_partition_manager_core PROPERTIES TIMEOUT 1500 COST 424)
message(STATUS "Added unit test: test_partition_manager_core")

# The five Create Image lock runtime shapes each launch the full PowerShell guard
# fixture. Register each data row independently so one slow row cannot consume
# the aggregate core test's deadline or conceal which shape failed.
add_executable(test_partition_image_volume_lock
    unit/test_partition_image_volume_lock.cpp
)
set_target_properties(test_partition_image_volume_lock PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_partition_image_volume_lock PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_partition_image_volume_lock PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_partition_image_volume_lock PRIVATE QT_NO_KEYWORDS)
add_test(NAME test_partition_image_volume_lock_whole_disk
         COMMAND test_partition_image_volume_lock
                 scriptBuilder_createImageVolumeLocksRuntime:whole-disk
                 -o "${TEST_OUTPUT_DIR}/test_partition_image_volume_lock_whole_disk.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
add_test(NAME test_partition_image_volume_lock_selected_partition
         COMMAND test_partition_image_volume_lock
                 scriptBuilder_createImageVolumeLocksRuntime:selected-partition
                 -o "${TEST_OUTPUT_DIR}/test_partition_image_volume_lock_selected_partition.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
add_test(NAME test_partition_image_volume_lock_selected_mbr_unpinned_guid
         COMMAND test_partition_image_volume_lock
                 scriptBuilder_createImageVolumeLocksRuntime:selected-mbr-unpinned-guid
                 -o "${TEST_OUTPUT_DIR}/test_partition_image_volume_lock_selected_mbr_unpinned_guid.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
add_test(NAME test_partition_image_volume_lock_offline_whole_disk
         COMMAND test_partition_image_volume_lock
                 scriptBuilder_createImageVolumeLocksRuntime:offline-whole-disk
                 -o "${TEST_OUTPUT_DIR}/test_partition_image_volume_lock_offline_whole_disk.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
add_test(NAME test_partition_image_volume_lock_offline_selected_partition
         COMMAND test_partition_image_volume_lock
                 scriptBuilder_createImageVolumeLocksRuntime:offline-selected-partition
                 -o "${TEST_OUTPUT_DIR}/test_partition_image_volume_lock_offline_selected_partition.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(
    test_partition_image_volume_lock_whole_disk
    test_partition_image_volume_lock_selected_partition
    test_partition_image_volume_lock_selected_mbr_unpinned_guid
    test_partition_image_volume_lock_offline_whole_disk
    test_partition_image_volume_lock_offline_selected_partition
    # Above the program's own 600 s bound on the fixture (see the test), so the test, not CTest, reports it.
    PROPERTIES TIMEOUT 660
)
message(STATUS "Added five Create Image source-lock runtime tests")

# test_partition_os_migration - Migrate OS's plan, refusals and script, with no disk involved
add_executable(test_partition_os_migration
    unit/test_partition_os_migration.cpp
)
set_target_properties(test_partition_os_migration PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_partition_os_migration PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_partition_os_migration PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_partition_os_migration PRIVATE QT_NO_KEYWORDS)
add_test(NAME test_partition_os_migration COMMAND test_partition_os_migration
         -o "${TEST_OUTPUT_DIR}/test_partition_os_migration.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_partition_os_migration")

# test_elevated_helper_connection - the real helper over a real pipe. Runs only in an elevated
# process, which is an elevated CI step of its own (ci.yml), and skips everywhere else.
add_executable(test_elevated_helper_connection
    unit/test_elevated_helper_connection.cpp
)
set_target_properties(test_elevated_helper_connection PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevated_helper_connection PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_elevated_helper_connection PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_elevated_helper_connection PRIVATE QT_NO_KEYWORDS)
add_dependencies(test_elevated_helper_connection sak_elevated_helper)
add_test(NAME test_elevated_helper_connection COMMAND test_elevated_helper_connection
         -o "${TEST_OUTPUT_DIR}/test_elevated_helper_connection.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_elevated_helper_connection PROPERTIES TIMEOUT 300)
message(STATUS "Added unit test: test_elevated_helper_connection")

# test_partition_operation_requests - what the panel and the certification step both queue
add_executable(test_partition_operation_requests
    unit/test_partition_operation_requests.cpp
    support/junction_fixture.h
)
set_target_properties(test_partition_operation_requests PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_partition_operation_requests PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_partition_operation_requests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_partition_operation_requests PRIVATE QT_NO_KEYWORDS)
add_test(NAME test_partition_operation_requests COMMAND test_partition_operation_requests
         -o "${TEST_OUTPUT_DIR}/test_partition_operation_requests.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_partition_operation_requests")

# test_partition_manager_controller - async preflight/apply/verification state machine
add_executable(test_partition_manager_controller
    unit/test_partition_manager_controller.cpp
    ../src/core/partition_manager_controller.cpp
    ../include/sak/partition_manager_controller.h
)
set_target_properties(test_partition_manager_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_partition_manager_controller PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_partition_manager_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_partition_manager_controller PRIVATE
    SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
)
add_test(NAME test_partition_manager_controller COMMAND test_partition_manager_controller
         -o "${TEST_OUTPUT_DIR}/test_partition_manager_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_partition_manager_controller")

# App-driven external restore proof uses production runtime, never the controller unit test's
# substitute executor. This helper is not an unattended destructive CTest.
set(SAK_PARTITION_LIVE_CERTIFIER_SOURCES
    certification/partition_manager_live_certifier.cpp
    certification/partition_manager_scenario_step.cpp
    certification/partition_manager_scenario_step.h
    ${SAK_PARTITION_CORE_RUNTIME_SOURCES}
    ${SAK_WINDOWS_PROCESS_JOB_SOURCES}
    ../src/core/app_paths.cpp
    ../src/core/run_virtual_disks.cpp
    ../src/core/elevation_manager.cpp
    ../src/core/program_integrity.cpp
    ../src/core/file_hash.cpp
    ../src/core/partition_manager_controller.cpp
    ../src/core/partition_report_generator.cpp
    ../include/sak/elevation_manager.h
    ../include/sak/file_hash.h
    ../include/sak/partition_manager_controller.h
    # The assistant's create_restore_point engine, which the operation proof runs in-process.
    ../src/core/restore_point_manager.cpp
    ../include/sak/restore_point_manager.h
)
add_executable(partition_manager_live_certifier ${SAK_PARTITION_LIVE_CERTIFIER_SOURCES})
# It compiles program_integrity.cpp itself, which includes the script-types pin and the web host
# DLLs' pin (generated per configuration below the build's include folder).
add_dependencies(partition_manager_live_certifier sak_script_types sak_web_host_pins)
target_include_directories(partition_manager_live_certifier PRIVATE
    "${CMAKE_BINARY_DIR}/include/$<CONFIG>")
set_target_properties(partition_manager_live_certifier PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(partition_manager_live_certifier PRIVATE
    Qt6::Core Qt6::CorePrivate Qt6::Concurrent ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS} virtdisk
)
target_include_directories(partition_manager_live_certifier PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    "${CMAKE_CURRENT_BINARY_DIR}/partition_manager_code_digest"
)

# Conservatively bind the complete first-party public-header tree. This includes transitive
# partition dependencies; an unrelated public-header change may require a fresh certification,
# but no undeclared header edit may silently reuse an earlier source stamp.
file(GLOB_RECURSE SAK_PARTITION_CERTIFICATION_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/include/sak/*.h"
    "${CMAKE_SOURCE_DIR}/include/sak/*.hpp"
)
# The linked codec archive contains both upstream C and the separately compiled first-party
# shim. Derive their files from the actual targets, not a second hand-maintained source list.
get_target_property(SAK_PARTITION_CODEC_SOURCES sak_lzfse SOURCES)
get_target_property(SAK_PARTITION_CODEC_SOURCE_DIR sak_lzfse SOURCE_DIR)
get_target_property(SAK_PARTITION_SHIM_SOURCES sak_lzfse_shim SOURCES)
list(REMOVE_ITEM SAK_PARTITION_CODEC_SOURCES "$<TARGET_OBJECTS:sak_lzfse_shim>")
set(SAK_PARTITION_CODEC_INPUTS)
foreach(codec_source IN LISTS SAK_PARTITION_CODEC_SOURCES SAK_PARTITION_SHIM_SOURCES)
    if(codec_source MATCHES "\\$<")
        message(FATAL_ERROR "Unbound conditional codec source: ${codec_source}")
    endif()
    file(REAL_PATH "${codec_source}" codec_path BASE_DIRECTORY "${SAK_PARTITION_CODEC_SOURCE_DIR}")
    list(APPEND SAK_PARTITION_CODEC_INPUTS "${codec_path}")
endforeach()
file(GLOB_RECURSE SAK_PARTITION_CODEC_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/third_party/lzfse/src/*.h"
)
include("${CMAKE_SOURCE_DIR}/cmake/SakSourceFingerprint.cmake")
sak_compute_source_fingerprint(SAK_PARTITION_CERTIFIER_SOURCE_SHA256 "${CMAKE_SOURCE_DIR}"
    ${SAK_PARTITION_LIVE_CERTIFIER_SOURCES}
    ${SAK_PARTITION_CERTIFICATION_HEADERS}
    ${SAK_PARTITION_CODEC_INPUTS}
    ${SAK_PARTITION_CODEC_HEADERS}
    "${CMAKE_SOURCE_DIR}/CMakeLists.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    "${CMAKE_SOURCE_DIR}/cmake/SakSourceFingerprint.cmake"
    "${CMAKE_SOURCE_DIR}/scripts/verify_source_fingerprint.py"
)
# Only the reporting entrypoint consumes the stamp. A changed stamp must not needlessly
# rebuild every linked runtime object whose own source and compile settings are unchanged.
set_property(SOURCE certification/partition_manager_live_certifier.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS
    SAK_PARTITION_CERTIFIER_SOURCE_SHA256="${SAK_PARTITION_CERTIFIER_SOURCE_SHA256}"
)
# Retain the exact digest preimage beside the executable. Verification can rehash these source
# inputs and compare the manifest digest with the stamp reported by the executed helper.
set(SAK_PARTITION_CERTIFIER_SOURCE_MANIFEST
    "${CMAKE_CURRENT_BINARY_DIR}/partition_manager_live_certifier.sources.txt"
)
file(GENERATE OUTPUT "${SAK_PARTITION_CERTIFIER_SOURCE_MANIFEST}"
    CONTENT "${SAK_PARTITION_CERTIFIER_SOURCE_SHA256_RECORDS}"
    NEWLINE_STYLE LF
)
sak_add_source_fingerprint_guard(partition_manager_live_certifier "${CMAKE_SOURCE_DIR}"
    "${SAK_PARTITION_CERTIFIER_SOURCE_MANIFEST}" "${SAK_PARTITION_CERTIFIER_SOURCE_SHA256}"
    sak_lzfse sak_lzfse_shim
)
add_custom_command(TARGET partition_manager_live_certifier POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SAK_PARTITION_CERTIFIER_SOURCE_MANIFEST}"
        "$<TARGET_FILE_DIR:partition_manager_live_certifier>/partition_manager_live_certifier.sources.txt"
    VERBATIM
)
message(STATUS "Added app-driven certification helper: partition_manager_live_certifier")

# partition_file_recovery_certifier - external lab helper for live-volume Data Recovery proof
add_executable(partition_file_recovery_certifier
    certification/partition_file_recovery_certifier.cpp
    ../src/core/file_recovery_engine.cpp
    ../include/sak/file_recovery_engine.h
)
set_target_properties(partition_file_recovery_certifier PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(partition_file_recovery_certifier PRIVATE
    # file_recovery_engine.cpp resolves its restore destination with sak::no_follow.
    sak_foundation
    Qt6::Core
)
target_include_directories(partition_file_recovery_certifier PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
message(STATUS "Added certification helper: partition_file_recovery_certifier")

# partition_filesystem_probe_certifier - external lab helper for raw filesystem metadata proof
add_executable(partition_filesystem_probe_certifier
    certification/partition_filesystem_probe_certifier.cpp
    ../src/core/apfs_crypto.cpp
    ../src/core/apfs_keybag.cpp
    ../src/core/bounded_inflate.cpp
    ../src/core/partition_apfs_file_system_reader.cpp
    ../src/core/partition_apfs_writer.cpp
    ../src/core/partition_file_system_detector.cpp
    ../src/core/partition_hfs_file_system_reader.cpp
    ../src/core/partition_hfs_file_system_writer.cpp
    ../src/core/partition_raw_device_io.cpp
    ../include/sak/partition_file_system_detector.h
    ../include/sak/partition_apfs_file_system_reader.h
    ../include/sak/partition_apfs_writer.h
    ../include/sak/partition_hfs_file_system_reader.h
    ../include/sak/partition_raw_device_io.h
)
set_target_properties(partition_filesystem_probe_certifier PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(partition_filesystem_probe_certifier PRIVATE
    # The readers' export guard (partition_export_containment.h) resolves with sak::no_follow.
    sak_foundation
    Qt6::Core ZLIB::ZLIB sak_lzfse
)
target_include_directories(partition_filesystem_probe_certifier PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
find_program(SAK_TEST_POWERSHELL_PATH
    NAMES pwsh.exe pwsh powershell.exe powershell
    HINTS
        "$ENV{ProgramFiles}/PowerShell/7"
        "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0")
if(NOT SAK_TEST_POWERSHELL_PATH OR NOT EXISTS "${SAK_TEST_POWERSHELL_PATH}")
    message(FATAL_ERROR
            "PowerShell is required for registered filesystem certification and writer tests; "
            "refusing to configure a suite that silently omits them.")
endif()
add_test(NAME test_partition_filesystem_probe_certifier
         COMMAND "${SAK_TEST_POWERSHELL_PATH}"
                 -NoProfile
                 -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_filesystem_probe_certifier.ps1"
                 -CertifierPath "$<TARGET_FILE:partition_filesystem_probe_certifier>"
                 -OutputRoot "${TEST_OUTPUT_DIR}/partition_filesystem_probe_certifier"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
message(STATUS "Added certification helper test: test_partition_filesystem_probe_certifier")
message(STATUS "Added certification helper: partition_filesystem_probe_certifier")

# file_management_live_certifier - live APFS/HFS File Management bridge proof
add_executable(file_management_live_certifier
    certification/file_management_live_certifier.cpp
    ../src/core/advanced_search_worker.cpp
    ../src/core/drive_root_type.cpp
    ../src/core/file_hash.cpp
    ../src/core/file_management_file_system.cpp
    ../src/core/logger.cpp
    ../src/core/log_file_sink.cpp
    ../src/core/no_follow_fs.cpp
    ../src/core/apfs_crypto.cpp
    ../src/core/apfs_keybag.cpp
    ../src/core/bounded_inflate.cpp
    ../src/core/partition_apfs_file_system_reader.cpp
    ../src/core/partition_apfs_writer.cpp
    ../src/core/partition_ext_file_system_reader.cpp
    ../src/core/partition_file_system_detector.cpp
    ../src/core/partition_file_system_registry.cpp
    ../src/core/partition_hfs_file_system_reader.cpp
    ../src/core/partition_hfs_file_system_writer.cpp
    ../src/core/partition_raw_device_io.cpp
    ../src/threading/duplicate_finder_worker.cpp
    ../src/threading/worker_base.cpp
    ../src/threading/thread_custody.cpp
    ../include/sak/advanced_search_worker.h
    ../include/sak/duplicate_finder_worker.h
    ../include/sak/file_hash.h
    ../include/sak/file_management_file_system.h
    ../include/sak/partition_apfs_file_system_reader.h
    ../include/sak/partition_apfs_writer.h
    ../include/sak/partition_ext_file_system_reader.h
    ../include/sak/partition_file_system_detector.h
    ../include/sak/partition_file_system_registry.h
    ../include/sak/partition_hfs_file_system_reader.h
    ../include/sak/partition_raw_device_io.h
    ../include/sak/worker_base.h
)
set_target_properties(file_management_live_certifier PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(file_management_live_certifier PRIVATE
    # file_management_file_system.cpp writes through app_paths::stageFile (F-L4-3).
    sak_foundation
    Qt6::Core Qt6::Gui Qt6::Concurrent ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(file_management_live_certifier PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
message(STATUS "Added certification helper: file_management_live_certifier")

# flash_live_certifier - LIVE, DESTRUCTIVE raw-disk cert of the Batch 4 FlashWorker
# memory-safety fixes. Run manually + elevated against a disposable removable USB
# (it hard-refuses non-USB / system / oversized disks).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/certification/flash_live_certifier.cpp")
    add_executable(flash_live_certifier
        certification/flash_live_certifier.cpp
        ../src/threading/flash_worker.cpp
        # The volumes dismounted and the disk offline before the write, as FlashCoordinator does.
        ../src/core/drive_unmounter.cpp
        ../include/sak/drive_unmounter.h
        ../src/core/drive_scanner.cpp
        ../include/sak/drive_scanner.h
        ../src/threading/worker_base.cpp
        ../src/threading/thread_custody.cpp
        ../src/core/image_source.cpp
        ../src/core/decompressor_factory.cpp
        ../src/core/streaming_decompressor.cpp
        ../src/core/gzip_decompressor.cpp
        ../src/core/bzip2_decompressor.cpp
        ../src/core/xz_decompressor.cpp
        ../src/core/file_hash.cpp
        ../src/core/keep_awake.cpp
        ../src/core/logger.cpp
        ../src/core/log_file_sink.cpp
        ../src/core/no_follow_fs.cpp
        ../include/sak/flash_worker.h
        ../include/sak/image_source.h
        ../include/sak/worker_base.h
        ../include/sak/streaming_decompressor.h
        ../include/sak/decompressor_factory.h
        ../include/sak/gzip_decompressor.h
        ../include/sak/bzip2_decompressor.h
        ../include/sak/xz_decompressor.h
    )
    set_target_properties(flash_live_certifier PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(flash_live_certifier PRIVATE
        Qt6::Core Qt6::Concurrent ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA sak_lzfse ${PLATFORM_LIBS}
    )
    target_include_directories(flash_live_certifier PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    message(STATUS "Added certification helper: flash_live_certifier")
endif()

# ventoy_live_certifier - LIVE, DESTRUCTIVE: "Add to a Ventoy drive" on a disposable USB stick
# through the product's VentoyDriveWriter (v0.9.4). Run manually + elevated on a test PC; it
# refuses a disk whose size is not the pinned one, and anything Get-Disk calls boot or system.
add_executable(ventoy_live_certifier certification/ventoy_live_certifier.cpp)
set_target_properties(ventoy_live_certifier PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(ventoy_live_certifier PRIVATE
    sak_core sak_foundation Qt6::Core Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(ventoy_live_certifier PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_file_management_live_certifier_gate
         COMMAND "${SAK_TEST_POWERSHELL_PATH}"
                 -NoProfile
                 -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_file_management_live_certifier_gate.ps1"
                 -CertifierPath "$<TARGET_FILE:file_management_live_certifier>"
                 -OutputRoot "${TEST_OUTPUT_DIR}/file_management_live_certifier_gate"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
message(STATUS "Added live-certifier gate self-test: test_file_management_live_certifier_gate")

add_test(NAME test_sak_apfs_writer_cli
         COMMAND "${SAK_TEST_POWERSHELL_PATH}"
                 -NoProfile
                 -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_sak_apfs_writer_cli.ps1"
                 -CliPath "$<TARGET_FILE:sak_apfs_writer_cli>"
                 -OutputRoot "${TEST_OUTPUT_DIR}/sak_apfs_writer_cli"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
message(STATUS "Added APFS writer CLI self-test: test_sak_apfs_writer_cli")

add_test(NAME test_sak_hfs_writer_cli
         COMMAND "${SAK_TEST_POWERSHELL_PATH}"
                 -NoProfile
                 -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_sak_hfs_writer_cli.ps1"
                 -CliPath "$<TARGET_FILE:sak_hfs_writer_cli>"
                 -CertifierPath "$<TARGET_FILE:partition_filesystem_probe_certifier>"
                 -OutputRoot "${TEST_OUTPUT_DIR}/sak_hfs_writer_cli"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
message(STATUS "Added HFS writer CLI self-test: test_sak_hfs_writer_cli")

# test_partition_manager_panel - GUI chrome guard for AOMEI-style layout
add_executable(test_partition_manager_panel
    unit/test_partition_manager_panel.cpp
    ../src/gui/partition_manager_panel.cpp
    ../src/core/partition_manager_controller.cpp
    ../resources/icons.qrc
    ../include/sak/partition_manager_panel.h
    ../include/sak/partition_manager_controller.h
)
set_target_properties(test_partition_manager_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_partition_manager_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Widgets Qt6::Test sak_lzfse ${PLATFORM_LIBS}
)
target_compile_definitions(test_partition_manager_panel PRIVATE
    SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
)
target_include_directories(test_partition_manager_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_partition_manager_panel COMMAND test_partition_manager_panel
         -o "${TEST_OUTPUT_DIR}/test_partition_manager_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_partition_manager_panel PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)
# The ribbon's icons again at scale 1.5: each drawn at exactly its device size, not with the
# ratio applied twice and shrunk to fit.
# And ThemedIconEngine::pixmap asked directly, which only goes wrong where the app's ratio is not 1.
add_test(NAME test_partition_manager_panel_icons_scaled
         COMMAND test_partition_manager_panel ribbonIconsAreDrawnAtTheirDeviceSize
                 themedIconPixmapIsTheDeviceSizeAskedFor
                 -o "${TEST_OUTPUT_DIR}/test_partition_manager_panel_icons_scaled.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_partition_manager_panel_icons_scaled PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5"
)
message(STATUS "Added unit test: test_partition_manager_panel")

# test_wifi_manager_panel --- SSID injection safety in buildWindowsScript
add_executable(test_wifi_manager_panel
    unit/test_wifi_manager_panel.cpp
    ../resources/icons.qrc
    support/junction_fixture.h
)
set_target_properties(test_wifi_manager_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_wifi_manager_panel PRIVATE
    sak_gui sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_wifi_manager_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/third_party/qrcodegen
)
add_test(NAME test_wifi_manager_panel COMMAND test_wifi_manager_panel
         -o "${TEST_OUTPUT_DIR}/test_wifi_manager_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# The icon-only buttons on its field rows again at scale 1.5: one square in logical pixels at any
# scale, the icon whole and centered.
add_test(NAME test_wifi_manager_panel_icons_scaled
         COMMAND test_wifi_manager_panel fieldRowIconButtonsAreFieldHeightSquares
                 -o "${TEST_OUTPUT_DIR}/test_wifi_manager_panel_icons_scaled.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_wifi_manager_panel_icons_scaled PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5")
message(STATUS "Added unit test: test_wifi_manager_panel")

# test_file_explorer_breadcrumb --- path segmentation incl. UNC targets
add_executable(test_file_explorer_breadcrumb
    unit/test_file_explorer_breadcrumb.cpp
)
set_target_properties(test_file_explorer_breadcrumb PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_explorer_breadcrumb PRIVATE
    sak_gui
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_explorer_breadcrumb PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_explorer_breadcrumb COMMAND test_file_explorer_breadcrumb
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_breadcrumb.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_explorer_breadcrumb")

# test_file_explorer_properties_calc --- size-walk completeness + hash labeling
add_executable(test_file_explorer_properties_calc
    unit/test_file_explorer_properties_calc.cpp
)
set_target_properties(test_file_explorer_properties_calc PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_explorer_properties_calc PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_explorer_properties_calc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_explorer_properties_calc COMMAND test_file_explorer_properties_calc
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_properties_calc.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_explorer_properties_calc")

# test_iso_analyzer --- Windows-vs-Linux install-media classification (P12-09)
add_executable(test_iso_analyzer
    unit/test_iso_analyzer.cpp
)
set_target_properties(test_iso_analyzer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_iso_analyzer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_iso_analyzer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_iso_analyzer COMMAND test_iso_analyzer
         -o "${TEST_OUTPUT_DIR}/test_iso_analyzer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_iso_analyzer")

# test_user_profile_restore_selection --- folder selection -> manifest (P12-25)
add_executable(test_user_profile_restore_selection
    unit/test_user_profile_restore_selection.cpp
)
set_target_properties(test_user_profile_restore_selection PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_profile_restore_selection PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_user_profile_restore_selection PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_profile_restore_selection COMMAND test_user_profile_restore_selection
         -o "${TEST_OUTPUT_DIR}/test_user_profile_restore_selection.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_user_profile_restore_selection")

# test_diagnostic_controller - suite state machine, cancellation, error handling
add_executable(test_diagnostic_controller
    unit/test_diagnostic_controller.cpp
)
set_target_properties(test_diagnostic_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_diagnostic_controller PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Concurrent ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_diagnostic_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_diagnostic_controller COMMAND test_diagnostic_controller
         -o "${TEST_OUTPUT_DIR}/test_diagnostic_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_diagnostic_controller")

# test_hardware_inventory_scanner --- WMI parsing + volume-to-disk mapping
add_executable(test_hardware_inventory_scanner
    unit/test_hardware_inventory_scanner.cpp
)
set_target_properties(test_hardware_inventory_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_hardware_inventory_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Concurrent ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_hardware_inventory_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_hardware_inventory_scanner COMMAND test_hardware_inventory_scanner
         -o "${TEST_OUTPUT_DIR}/test_hardware_inventory_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_hardware_inventory_scanner")

# test_thermal_monitor - timer behavior and polling
add_executable(test_thermal_monitor
    unit/test_thermal_monitor.cpp
)
set_target_properties(test_thermal_monitor PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_thermal_monitor PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_thermal_monitor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_thermal_monitor COMMAND test_thermal_monitor
         -o "${TEST_OUTPUT_DIR}/test_thermal_monitor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_thermal_monitor")

# test_dedicated_threads - CPU-bound jobs stay off Windows' shared thread pool
add_executable(test_dedicated_threads
    unit/test_dedicated_threads.cpp
    support/thread_pool_probe.h
)
set_target_properties(test_dedicated_threads PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_dedicated_threads PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_dedicated_threads PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_dedicated_threads COMMAND test_dedicated_threads
         -o "${TEST_OUTPUT_DIR}/test_dedicated_threads.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_dedicated_threads")

# test_diagnostic_report_generator - HTML, JSON, CSV report output
add_executable(test_diagnostic_report_generator
    unit/test_diagnostic_report_generator.cpp
    support/junction_fixture.h
)
set_target_properties(test_diagnostic_report_generator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_diagnostic_report_generator PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_diagnostic_report_generator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_diagnostic_report_generator COMMAND test_diagnostic_report_generator
         -o "${TEST_OUTPUT_DIR}/test_diagnostic_report_generator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_diagnostic_report_generator")

# test_cpu_benchmark_worker - construction, result defaults, signal types
add_executable(test_cpu_benchmark_worker
    unit/test_cpu_benchmark_worker.cpp
)
set_target_properties(test_cpu_benchmark_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_cpu_benchmark_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_cpu_benchmark_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_cpu_benchmark_worker COMMAND test_cpu_benchmark_worker
         -o "${TEST_OUTPUT_DIR}/test_cpu_benchmark_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_cpu_benchmark_worker")

# test_disk_benchmark_worker - construction, config, result defaults
add_executable(test_disk_benchmark_worker
    unit/test_disk_benchmark_worker.cpp
    # With SAK_CORE_TEST_HOOKS: the suite checks where a run's test file goes.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/disk_benchmark_worker.cpp
)
set_target_properties(test_disk_benchmark_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_disk_benchmark_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_disk_benchmark_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_disk_benchmark_worker PRIVATE SAK_CORE_TEST_HOOKS)
add_test(NAME test_disk_benchmark_worker COMMAND test_disk_benchmark_worker
         -o "${TEST_OUTPUT_DIR}/test_disk_benchmark_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_disk_benchmark_worker")

# test_memory_benchmark_worker - construction, result defaults
add_executable(test_memory_benchmark_worker
    unit/test_memory_benchmark_worker.cpp
)
set_target_properties(test_memory_benchmark_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_memory_benchmark_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_memory_benchmark_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_memory_benchmark_worker COMMAND test_memory_benchmark_worker
         -o "${TEST_OUTPUT_DIR}/test_memory_benchmark_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_memory_benchmark_worker")

# test_stress_test_worker - construction, config, result defaults
add_executable(test_stress_test_worker
    unit/test_stress_test_worker.cpp
    # With SAK_CORE_TEST_HOOKS: the suite checks where a disk stress run's file goes.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/stress_test_worker.cpp
)
set_target_properties(test_stress_test_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_stress_test_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_stress_test_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_stress_test_worker PRIVATE SAK_CORE_TEST_HOOKS)
add_test(NAME test_stress_test_worker COMMAND test_stress_test_worker
         -o "${TEST_OUTPUT_DIR}/test_stress_test_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_stress_test_worker")

# ============================================================================
# Unit Tests - Phase 4: Comprehensive Coverage
# ============================================================================

# --- Tier 1: Security & Data Integrity ---

# test_encryption - AES-256-CBC round-trip, wrong password, corrupted ciphertext
add_executable(test_encryption
    unit/test_encryption.cpp
)
set_target_properties(test_encryption PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_encryption PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_encryption PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_encryption COMMAND test_encryption
         -o "${TEST_OUTPUT_DIR}/test_encryption.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_encryption")

# test_backup_file_codec - streaming per-file compression/encryption container
add_executable(test_backup_file_codec
    unit/test_backup_file_codec.cpp
)
set_target_properties(test_backup_file_codec PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_backup_file_codec PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_backup_file_codec PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_backup_file_codec COMMAND test_backup_file_codec
         -o "${TEST_OUTPUT_DIR}/test_backup_file_codec.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_backup_file_codec")

# test_file_hash - MD5/SHA256, verify correct/incorrect, progress, cancellation
add_executable(test_file_hash
    unit/test_file_hash.cpp
)
set_target_properties(test_file_hash PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_hash PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_hash PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_hash COMMAND test_file_hash
         -o "${TEST_OUTPUT_DIR}/test_file_hash.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_hash")

# test_media_read_back - a file read back from its drive, with Windows' file cache bypassed
add_executable(test_media_read_back
    unit/test_media_read_back.cpp
)
set_target_properties(test_media_read_back PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_media_read_back PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_media_read_back PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_media_read_back COMMAND test_media_read_back
         -o "${TEST_OUTPUT_DIR}/test_media_read_back.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_media_read_back")

# test_path_utils - safe path, traversal, pattern matching, directory size
add_executable(test_path_utils
    unit/test_path_utils.cpp
)
set_target_properties(test_path_utils PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_path_utils PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_path_utils PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_path_utils COMMAND test_path_utils
         -o "${TEST_OUTPUT_DIR}/test_path_utils.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_path_utils")

# test_secure_memory - wipe
add_executable(test_secure_memory
    unit/test_secure_memory.cpp
)
set_target_properties(test_secure_memory PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_secure_memory PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_secure_memory PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_secure_memory COMMAND test_secure_memory
         -o "${TEST_OUTPUT_DIR}/test_secure_memory.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_secure_memory")

# test_input_validator - path/string/numeric validation, safe arithmetic, buffer validation
add_executable(test_input_validator
    unit/test_input_validator.cpp
)
set_target_properties(test_input_validator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_input_validator PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_input_validator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_input_validator COMMAND test_input_validator
         -o "${TEST_OUTPUT_DIR}/test_input_validator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_input_validator")

# --- Tier 2: Core Business Logic ---

# test_decompressor_factory - format detection, isCompressed, factory create
add_executable(test_decompressor_factory
    unit/test_decompressor_factory.cpp
)
set_target_properties(test_decompressor_factory PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_decompressor_factory PRIVATE
    sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_decompressor_factory PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_decompressor_factory COMMAND test_decompressor_factory
         -o "${TEST_OUTPUT_DIR}/test_decompressor_factory.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_decompressor_factory")

# test_config_manager - singleton, get/set, defaults, signals, typed accessors
add_executable(test_config_manager
    unit/test_config_manager.cpp
    ${SAK_CORE_CONFIG_TEST_HOOK_SOURCES}
    ${SAK_CORE_APP_PATHS_TEST_HOOK_SOURCES}
)
target_compile_definitions(test_config_manager PRIVATE SAK_CORE_TEST_HOOKS)
set_target_properties(test_config_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_config_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_config_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_config_manager COMMAND test_config_manager
         -o "${TEST_OUTPUT_DIR}/test_config_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
target_compile_definitions(test_config_manager PRIVATE SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
message(STATUS "Added unit test: test_config_manager")

# test_config_schema_versioning - R5-G23-5: persisted schema_version; current
# round-trip, older-version migrate (no data loss), newer-version preserve+unhealthy
add_executable(test_config_schema_versioning
    unit/test_config_schema_versioning.cpp
    ${SAK_CORE_CONFIG_TEST_HOOK_SOURCES}
)
target_compile_definitions(test_config_schema_versioning PRIVATE SAK_CORE_TEST_HOOKS)
set_target_properties(test_config_schema_versioning PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_config_schema_versioning PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_config_schema_versioning PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_config_schema_versioning COMMAND test_config_schema_versioning
         -o "${TEST_OUTPUT_DIR}/test_config_schema_versioning.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_config_schema_versioning")

# test_smart_file_filter - dangerous files, size limits, pattern/folder exclusion
add_executable(test_smart_file_filter
    unit/test_smart_file_filter.cpp
)
set_target_properties(test_smart_file_filter PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_smart_file_filter PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_smart_file_filter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_smart_file_filter COMMAND test_smart_file_filter
         -o "${TEST_OUTPUT_DIR}/test_smart_file_filter.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_smart_file_filter")

# test_recycle_bin -- B8-23 guard: empty/wildcard/NUL paths refused before the
# SHFileOperationW shell call (wildcards would expand into a mass recycle).
add_executable(test_recycle_bin
    unit/test_recycle_bin.cpp
)
set_target_properties(test_recycle_bin PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_recycle_bin PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_recycle_bin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_recycle_bin COMMAND test_recycle_bin
         -o "${TEST_OUTPUT_DIR}/test_recycle_bin.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_recycle_bin")

# test_firewall_rule_auditor -- B9-11 pure conflict/port-overlap seams plus the
# live-firewall enumeration integration checks.
add_executable(test_firewall_rule_auditor
    unit/test_firewall_rule_auditor.cpp
)
set_target_properties(test_firewall_rule_auditor PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_firewall_rule_auditor PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_firewall_rule_auditor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_firewall_rule_auditor COMMAND test_firewall_rule_auditor
         -o "${TEST_OUTPUT_DIR}/test_firewall_rule_auditor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_firewall_rule_auditor")

# test_ethernet_config_manager -- snapshot serialization + B9-12 atomic saveToFile
# round-trip. (The netsh-driven restore/DHCP path is not unit-tested.)
add_executable(test_ethernet_config_manager
    unit/test_ethernet_config_manager.cpp
    support/junction_fixture.h
)
set_target_properties(test_ethernet_config_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ethernet_config_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ethernet_config_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ethernet_config_manager COMMAND test_ethernet_config_manager
         -o "${TEST_OUTPUT_DIR}/test_ethernet_config_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ethernet_config_manager")

# test_file_scanner - scan, filters, cancellation, static convenience methods
add_executable(test_file_scanner
    unit/test_file_scanner.cpp
)
set_target_properties(test_file_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_scanner COMMAND test_file_scanner
         -o "${TEST_OUTPUT_DIR}/test_file_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_scanner")

# test_file_explorer_types - File Explorer state and command registry
add_executable(test_file_explorer_types
    unit/test_file_explorer_types.cpp
)
set_target_properties(test_file_explorer_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_explorer_types PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_explorer_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_explorer_types COMMAND test_file_explorer_types
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_explorer_types")

# test_file_explorer_session_store - tab session serialization round trip
add_executable(test_file_explorer_session_store
    unit/test_file_explorer_session_store.cpp
)
set_target_properties(test_file_explorer_session_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_explorer_session_store PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_explorer_session_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_explorer_session_store COMMAND test_file_explorer_session_store
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_session_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_explorer_session_store")

# test_file_explorer_tag_store - app-level item tag persistence
add_executable(test_file_explorer_tag_store
    unit/test_file_explorer_tag_store.cpp
)
set_target_properties(test_file_explorer_tag_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_explorer_tag_store PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_explorer_tag_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_explorer_tag_store COMMAND test_file_explorer_tag_store
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_tag_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_explorer_tag_store")

# test_file_explorer_item_model - File Explorer model/view rows, roles, and sorting
add_executable(test_file_explorer_item_model
    unit/test_file_explorer_item_model.cpp
)
set_target_properties(test_file_explorer_item_model PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_explorer_item_model PRIVATE
    sak_core
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_file_explorer_item_model PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_explorer_item_model COMMAND test_file_explorer_item_model
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_item_model.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_explorer_item_model")

# test_file_management_explorer_panel - File Explorer shell and command-menu UI
add_executable(test_file_management_explorer_panel
    unit/test_file_management_explorer_panel.cpp
    ../resources/icons.qrc
)
set_target_properties(test_file_management_explorer_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_management_explorer_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Concurrent Qt6::Widgets Qt6::Test ZLIB::ZLIB sak_lzfse
    ${PLATFORM_LIBS}
)
target_include_directories(test_file_management_explorer_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_management_explorer_panel COMMAND test_file_management_explorer_panel
         -o "${TEST_OUTPUT_DIR}/test_file_management_explorer_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite runs on the offscreen platform: no windows appear on the
# developer desktop and stray focus changes cannot disturb the tests.
set_tests_properties(test_file_management_explorer_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The sidebar footer's buttons whole at the sidebar's minimum width, the navigation buttons'
# gap, and the icon buttons' squares with their icons whole, again at scale 1.5: one size in
# logical pixels at any scale, nothing cut short.
add_test(NAME test_file_management_explorer_panel_footer_scaled
         COMMAND test_file_management_explorer_panel
                 sidebarFooterButtonsAreWholeAtTheSidebarMinimum
                 omnibarNavigationButtonsAreSmallSpacingApart
                 explorerIconButtonsAreSquareForTheirRow
                 -o "${TEST_OUTPUT_DIR}/test_file_management_explorer_panel_footer_scaled.txt,txt"
                 -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_file_management_explorer_panel_footer_scaled PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5")
message(STATUS "Added unit test: test_file_management_explorer_panel")

# test_running_work_exit_guard - ask before exit / Run as Admin while work runs, then cancel
add_executable(test_running_work_exit_guard
    unit/test_running_work_exit_guard.cpp
)
sak_add_product_resources(test_running_work_exit_guard)
set_target_properties(test_running_work_exit_guard PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_running_work_exit_guard PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_running_work_exit_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_running_work_exit_guard COMMAND test_running_work_exit_guard
         -o "${TEST_OUTPUT_DIR}/test_running_work_exit_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform; the main window case answers its prompt itself.
set_tests_properties(test_running_work_exit_guard PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_running_work_exit_guard")

# test_app_installation_panel - the panel's connections and Chocolatey initialization run in
# every mode, the accessibility audit and the startup smoke included
add_executable(test_app_installation_panel
    unit/test_app_installation_panel.cpp
    ../resources/icons.qrc
)
set_target_properties(test_app_installation_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_installation_panel PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_app_installation_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_installation_panel COMMAND test_app_installation_panel
         -o "${TEST_OUTPUT_DIR}/test_app_installation_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform; the case answers its own message box.
set_tests_properties(test_app_installation_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_app_installation_panel")

# test_window_input - a focused panel's own shortcut wins over the main window's application-wide
# one, and the mouse wheel scrolls the view under the pointer (standard Windows behavior)
add_executable(test_window_input
    unit/test_window_input.cpp
)
sak_add_product_resources(test_window_input)
set_target_properties(test_window_input PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_window_input PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_window_input PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_window_input COMMAND test_window_input
         -o "${TEST_OUTPUT_DIR}/test_window_input.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_window_input PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_window_input")

# test_main_window_surface - a web page coming into the main window does not make the window anew.
# On the real desktop (_sak_lock_desktop_session): the offscreen platform has no Direct3D windows.
add_executable(test_main_window_surface
    unit/test_main_window_surface.cpp
)
sak_add_product_resources(test_main_window_surface)
set_target_properties(test_main_window_surface PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_main_window_surface PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_main_window_surface PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_main_window_surface COMMAND test_main_window_surface
         -o "${TEST_OUTPUT_DIR}/test_main_window_surface.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_main_window_surface")

# test_accessibility_audit - what the audit holds a widget to, and that the app and its dialogs pass
add_executable(test_accessibility_audit
    unit/test_accessibility_audit.cpp
)
sak_add_product_resources(test_accessibility_audit)
set_target_properties(test_accessibility_audit PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_accessibility_audit PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_accessibility_audit PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_accessibility_audit COMMAND test_accessibility_audit
         -o "${TEST_OUTPUT_DIR}/test_accessibility_audit.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_accessibility_audit PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 300)
message(STATUS "Added unit test: test_accessibility_audit")

# test_main_window_help - where the Help tab's links go and what the About tab claims
add_executable(test_main_window_help
    unit/test_main_window_help.cpp
)
sak_add_product_resources(test_main_window_help)
set_target_properties(test_main_window_help PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_main_window_help PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_main_window_help PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# The About tab's testing line is checked against the certification document's generated "What
# the site may say" block, read at test time.
target_compile_definitions(test_main_window_help PRIVATE
    SAK_CERTIFICATION_DOC="${CMAKE_CURRENT_SOURCE_DIR}/../docs/PARTITION_MANAGER_CERTIFICATION.md"
    SAK_THIRD_PARTY_LICENSES="${CMAKE_CURRENT_SOURCE_DIR}/../THIRD_PARTY_LICENSES.md"
)
add_test(NAME test_main_window_help COMMAND test_main_window_help
         -o "${TEST_OUTPUT_DIR}/test_main_window_help.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_main_window_help PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_main_window_help")

# test_app_theme - the main window's appearance: flat surfaces with 1px borders and no drop
# shadows; the theme follows Windows (Light / Dark / System) and every built tab renders in both
add_executable(test_app_theme
    unit/test_app_theme.cpp
)
sak_add_product_resources(test_app_theme)
set_target_properties(test_app_theme PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_theme PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_app_theme PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_theme COMMAND test_app_theme
         -o "${TEST_OUTPUT_DIR}/test_app_theme.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# 21 s in Release, but 1182 s and 1760 s under Debug + ASan on the last two nightlies (9aa97f95,
# 9170b149), the slowest suite there by far: the default limit, scaled, would be 1500 s. 600 s
# scaled is 3000 s, 1.7 times the slower of the two.
set_tests_properties(test_app_theme PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 600)
# The field-height checks and the explorer's "+" placement again at scale 1.5: one height in
# logical pixels at any scale, and the "+" right after the last tab at any scale.
add_test(NAME test_app_theme_fields_scaled
         COMMAND test_app_theme everySingleLineFieldIsOneHeight fieldRowButtonsShareTheFieldsCentre
                 explorerNewTabSitsRightAfterTheLastTab fieldRowIconOnlyButtonsAreSquare
                 -o "${TEST_OUTPUT_DIR}/test_app_theme_fields_scaled.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_app_theme_fields_scaled PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5" TIMEOUT 600)
message(STATUS "Added unit test: test_app_theme")

# test_ui_uniformity - docs/UI_STANDARD.md's measurable rules on every tab, sub-tab, dialog and
# wizard page of the real window, in both themes (SAK_THEME_SCREENSHOT_DIR saves each view,
# SAK_UI_AUDIT_REPORT writes every finding and measured value)
add_executable(test_ui_uniformity
    unit/test_ui_uniformity.cpp
    # With SAK_CORE_TEST_HOOKS: a stand-in for the download library's web. Showing the Linux ISO
    # dialog looks up every vendor's release, and the suite must reach no network.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/linux_iso_downloader.cpp
)
target_compile_definitions(test_ui_uniformity PRIVATE SAK_CORE_TEST_HOOKS)
sak_add_product_resources(test_ui_uniformity)
set_target_properties(test_ui_uniformity PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ui_uniformity PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_ui_uniformity PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ui_uniformity COMMAND test_ui_uniformity
         -o "${TEST_OUTPUT_DIR}/test_ui_uniformity.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# Builds every panel twice (both themes), as test_app_theme does; the same limit.
set_tests_properties(test_ui_uniformity PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 600)
# The same rules at scale 1.5: heights and spacing are logical pixels at any scale, and the owner
# judges the 1.5 build too (a text box the padding cuts shows first there).
add_test(NAME test_ui_uniformity_scaled COMMAND test_ui_uniformity
         -o "${TEST_OUTPUT_DIR}/test_ui_uniformity_scaled.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ui_uniformity_scaled PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5" TIMEOUT 600)
message(STATUS "Added unit test: test_ui_uniformity")

# test_checkable_header_view - the header's tri-state Select all box follows the rows, sets every
# shown row, and in a tree sets the leaves with the groups following
add_executable(test_checkable_header_view
    unit/test_checkable_header_view.cpp
)
set_target_properties(test_checkable_header_view PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_checkable_header_view PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_checkable_header_view PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_checkable_header_view COMMAND test_checkable_header_view
         -o "${TEST_OUTPUT_DIR}/test_checkable_header_view.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_checkable_header_view PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_checkable_header_view")

# test_theme_widget_states - what the theme draws for checked, selected, disabled, focused and
# placeholder states, containers, borders and link buttons, read back by pixel offscreen; and the
# color tokens' WCAG AA contrast in both themes
add_executable(test_theme_widget_states
    unit/test_theme_widget_states.cpp
    ../resources/icons.qrc
)
set_target_properties(test_theme_widget_states PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_theme_widget_states PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_theme_widget_states PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_theme_widget_states COMMAND test_theme_widget_states
         -o "${TEST_OUTPUT_DIR}/test_theme_widget_states.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_theme_widget_states PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_theme_widget_states")

# test_button_label_layout - every icon-and-text button's icon kUiIconTextGap from its text with
# the pair centered, an icon-only menu button's icon and chevron centered together, a bare chevron
# centered, and icon-only, text-only and left-aligned buttons left as Qt draws them, a neutral
# one-color glyph in its button's text color at 3:1, and a saturated one-color icon and a
# multi-color icon in their own, read back by
# pixel; at scale 1.0, and again at 1.5 and 1.25 (QT_SCALE_FACTOR) as
# test_button_label_layout_scaled and test_button_label_layout_scaled125
add_executable(test_button_label_layout
    unit/test_button_label_layout.cpp
    ../resources/icons.qrc
)
set_target_properties(test_button_label_layout PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_button_label_layout PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_button_label_layout PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_button_label_layout COMMAND test_button_label_layout
         -o "${TEST_OUTPUT_DIR}/test_button_label_layout.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_button_label_layout PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME test_button_label_layout_scaled COMMAND test_button_label_layout
         -o "${TEST_OUTPUT_DIR}/test_button_label_layout_scaled.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_button_label_layout_scaled PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5")
add_test(NAME test_button_label_layout_scaled125 COMMAND test_button_label_layout
         -o "${TEST_OUTPUT_DIR}/test_button_label_layout_scaled125.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_button_label_layout_scaled125 PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.25")
message(STATUS "Added unit test: test_button_label_layout")

# test_item_view_rows - every table, tree and row list draws hover, selection and alternate rows as
# one band across its viewport, a tree's indentation and the empty area past the last column too,
# under the real theme in both themes, read back by pixel; a check-box view lights on hover only and
# a header row not at all (a sectioned list's header keeps its separator line); at scale 1.0, and
# again at 1.5 (QT_SCALE_FACTOR) as test_item_view_rows_scaled
add_executable(test_item_view_rows
    unit/test_item_view_rows.cpp
    ../resources/icons.qrc
)
set_target_properties(test_item_view_rows PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_item_view_rows PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_item_view_rows PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_item_view_rows COMMAND test_item_view_rows
         -o "${TEST_OUTPUT_DIR}/test_item_view_rows.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_item_view_rows PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME test_item_view_rows_scaled COMMAND test_item_view_rows
         -o "${TEST_OUTPUT_DIR}/test_item_view_rows_scaled.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_item_view_rows_scaled PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5")
message(STATUS "Added unit test: test_item_view_rows")

# test_combo_add_entry - a drop-down's "Add" action as its top entry (owner, 2026-11-19): above a
# separator, drawn as an action, never the chosen value (keys, wheel and code pass over it), run
# by a click or Return with the choice kept or the added item chosen, and back after clear()
add_executable(test_combo_add_entry
    unit/test_combo_add_entry.cpp
)
set_target_properties(test_combo_add_entry PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_combo_add_entry PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_combo_add_entry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_combo_add_entry COMMAND test_combo_add_entry
         -o "${TEST_OUTPUT_DIR}/test_combo_add_entry.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_combo_add_entry PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_combo_add_entry")

# test_chevron_style - one chevron style, outlined (owner, 2026-11-19): no filled triangle glyph in
# src/ or include/, and every arrow and menu-indicator image the style sheets name is the outlined
# selector chevron set
add_executable(test_chevron_style
    unit/test_chevron_style.cpp
    ../resources/icons.qrc
)
set_target_properties(test_chevron_style PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_chevron_style PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_chevron_style PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_chevron_style PRIVATE
    SAK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
)
add_test(NAME test_chevron_style COMMAND test_chevron_style
         -o "${TEST_OUTPUT_DIR}/test_chevron_style.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_chevron_style PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_chevron_style")

# test_single_instance_guard - one instance per data folder (any spelling of it), a second launch
# asks the running one forward, and an elevated relaunch waits for its launcher to exit
add_executable(test_single_instance_guard
    unit/test_single_instance_guard.cpp
)
sak_add_product_resources(test_single_instance_guard)
set_target_properties(test_single_instance_guard PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_single_instance_guard PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_single_instance_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_single_instance_guard COMMAND test_single_instance_guard
         -o "${TEST_OUTPUT_DIR}/test_single_instance_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_single_instance_guard PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_single_instance_guard")

# test_file_management_file_system - File Management target bridge
add_executable(test_file_management_file_system
    unit/test_file_management_file_system.cpp
    support/junction_fixture.h
    support/numbered_files.h
    # Hooked build of the APFS writer: the suite drives its raw-commit path against a temporary
    # file through setRawDeviceTargetPredicateForTesting, which the product library omits.
    ${SAK_PARTITION_FS_TEST_HOOK_SOURCES_APFS_WRITER}
)
target_compile_definitions(test_file_management_file_system PRIVATE
    SAK_PARTITION_FS_TEST_HOOKS QT_NO_KEYWORDS
)
set_target_properties(test_file_management_file_system PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_management_file_system PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_file_management_file_system PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_management_file_system COMMAND test_file_management_file_system
         -o "${TEST_OUTPUT_DIR}/test_file_management_file_system.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_file_management_file_system")

# test_file_management_bulk_copy - the directory copies on a folder past the old per-folder cap.
# Each case writes 10,001 files and copies them: 126-208 s inside test_file_management_file_system,
# which crossed that suite's 300 s once on a slow hosted runner (run 46626855569, 2026-12-01). Moved
# here with a limit of their own; three times the slowest seen.
add_executable(test_file_management_bulk_copy
    unit/test_file_management_bulk_copy.cpp
    support/numbered_files.h
)
set_target_properties(test_file_management_bulk_copy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_file_management_bulk_copy PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_file_management_bulk_copy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_file_management_bulk_copy COMMAND test_file_management_bulk_copy
         -o "${TEST_OUTPUT_DIR}/test_file_management_bulk_copy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_file_management_bulk_copy PROPERTIES TIMEOUT 900)
message(STATUS "Added unit test: test_file_management_bulk_copy")

# test_process_runner - echo, exit code, stderr, timeout, cancellation, PowerShell
add_executable(test_process_runner
    unit/test_process_runner.cpp
)
set_target_properties(test_process_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_process_runner PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_process_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_process_runner COMMAND test_process_runner
         -o "${TEST_OUTPUT_DIR}/test_process_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_process_runner")

# test_hardware_guard - every native test binary dies before it reaches a real drive
add_executable(test_hardware_guard
    unit/test_hardware_guard.cpp
    support/test_hardware_guard.h
)
set_target_properties(test_hardware_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_hardware_guard PRIVATE Qt6::Core Qt6::Test ${PLATFORM_LIBS})
add_test(NAME test_hardware_guard COMMAND test_hardware_guard
         -o "${TEST_OUTPUT_DIR}/test_hardware_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_hardware_guard")

# test_windows_process_job - atomic startup containment and checked Job cleanup
add_executable(test_windows_process_job
    unit/test_windows_process_job.cpp
)
set_target_properties(test_windows_process_job PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_process_job PRIVATE
    sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Test
)
target_include_directories(test_windows_process_job PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_windows_process_job COMMAND test_windows_process_job
         -o "${TEST_OUTPUT_DIR}/test_windows_process_job.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_windows_process_job PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_windows_process_job")

# test_resource_soak - R5-G23-10 long-session handle/GDI/memory-growth soak
add_executable(test_resource_soak
    unit/test_resource_soak.cpp
)
set_target_properties(test_resource_soak PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_resource_soak PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_resource_soak PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_resource_soak COMMAND test_resource_soak
         -o "${TEST_OUTPUT_DIR}/test_resource_soak.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_resource_soak")

# test_smart_disk_analyzer - SmartReport parsing, health assessment
add_executable(test_ai_token_usage_tracker
    unit/test_ai_token_usage_tracker.cpp
)
set_target_properties(test_ai_token_usage_tracker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_token_usage_tracker PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_token_usage_tracker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_token_usage_tracker COMMAND test_ai_token_usage_tracker
         -o "${TEST_OUTPUT_DIR}/test_ai_token_usage_tracker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_token_usage_tracker")

# test_openai_responses_client - the OpenAI Responses route: ResponsesWire's request and response
# shapes, and ModelClient (which retired OpenAIResponsesClient) against loopback servers: streamed
# text, the credential fetched at send time, the tool-turn capability refusal, the vendor's error
# text, a broken stream, the model list, the 64 MiB body cap and a Stop that is not a failure.
# The two live OpenAI smoke cases skip unless SAK_AI_REAL_MODEL_TEST=1. Compiles resources/ai.qrc
# for the built-in vendor catalog the live cases route by.
add_executable(test_openai_responses_client
    unit/test_openai_responses_client.cpp
    ../resources/ai.qrc
)
set_target_properties(test_openai_responses_client PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_openai_responses_client PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_openai_responses_client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_openai_responses_client COMMAND test_openai_responses_client
         -o "${TEST_OUTPUT_DIR}/test_openai_responses_client.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_openai_responses_client PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_openai_responses_client")

# Model vendor groundwork (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1, 4.5): the vendor catalog and
# its reader (read from resources/ai.qrc, so that test compiles the resource in), the bounded
# event-stream reader, tool-call ids per wire, and exact cost arithmetic. Pure, no network.
add_executable(test_ai_model_vendor
    unit/test_ai_model_vendor.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_vendor PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_vendor PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_model_vendor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_vendor COMMAND test_ai_model_vendor
         -o "${TEST_OUTPUT_DIR}/test_ai_model_vendor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_vendor PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_vendor")

add_executable(test_ai_sse_decoder
    unit/test_ai_sse_decoder.cpp
)
set_target_properties(test_ai_sse_decoder PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_sse_decoder PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_sse_decoder PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_sse_decoder COMMAND test_ai_sse_decoder
         -o "${TEST_OUTPUT_DIR}/test_ai_sse_decoder.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_sse_decoder PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_sse_decoder")

add_executable(test_ai_model_call_id
    unit/test_ai_model_call_id.cpp
)
set_target_properties(test_ai_model_call_id PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_call_id PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_model_call_id PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_call_id COMMAND test_ai_model_call_id
         -o "${TEST_OUTPUT_DIR}/test_ai_model_call_id.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_call_id PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_call_id")

add_executable(test_ai_model_cost
    unit/test_ai_model_cost.cpp
)
set_target_properties(test_ai_model_cost PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_cost PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_model_cost PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_cost COMMAND test_ai_model_cost
         -o "${TEST_OUTPUT_DIR}/test_ai_model_cost.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_cost PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_cost")

# test_ai_model_price - price cards and the cost of a turn (plan 4.5): the vendored models.dev
# snapshot pinned by VENDOR.json and laid into the vendor rows, the source order (vendor list,
# price page, catalog, the technician's price, unknown), no charge and plan usage, OpenRouter's and
# xAI's reported costs from recorded streams, ModelClient's costed turns against a loopback server,
# and the technician's facts file (written without following a link: junction canary). Reads the
# vendor rows and the snapshot from resources/ai.qrc.
add_executable(test_ai_model_price
    unit/test_ai_model_price.cpp
    support/ai_vendor_fixture.h
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_price PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_price PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_price PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_price PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_price COMMAND test_ai_model_price
         -o "${TEST_OUTPUT_DIR}/test_ai_model_price.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_price PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_model_price")

# test_ai_chat_spend - the per-chat dollar cap (D8, plan 4.5): its setting in data/config ($1.00
# by default; never written through a link: junction canary), the ledger's reservations, refusals,
# settlement and uncertain spend, an unpriced model refused while capped, local and plan routes
# not counted, and ModelClient and the subagents' client against a loopback vendor (the 16,000-token
# output cap only while capped, refused before a byte is sent, the chain's context reserved, a
# subagent's turn counted against the same chat).
add_executable(test_ai_chat_spend
    unit/test_ai_chat_spend.cpp
    support/loopback_http_server.h
)
set_target_properties(test_ai_chat_spend PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_spend PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_chat_spend PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_chat_spend COMMAND test_ai_chat_spend
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_spend.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_chat_spend PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_chat_spend")

# test_ai_model_picker - the provider picker's and model list's data (plan 5, 4.5): vendors in
# order with their set-up state, every grayed model with its reason (a vendor's own refusal in its
# words), the list's and the technician's facts reaching ModelClient, hosted web search only where
# the vendor has it, a local model's tool calling confirmed by the technician, and the kept list's
# entries and refusals. Loopback servers; reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_model_picker
    unit/test_ai_model_picker.cpp
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_picker PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_picker PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_picker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_picker COMMAND test_ai_model_picker
         -o "${TEST_OUTPUT_DIR}/test_ai_model_picker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_picker PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_model_picker")

# test_ai_model_selection - the provider -> model -> reasoning -> thinking choice (the owner's picker
# ruling, 2026-11-19): set-up providers then Accounts, effort and thinking shown only where the
# capability record has them, the reset chain, the choice kept in the app folder's config only and
# read back through the chain, and a change during a turn applied from the next one.
add_executable(test_ai_model_selection
    unit/test_ai_model_selection.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_selection PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_selection PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_selection PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_selection COMMAND test_ai_model_selection
         -o "${TEST_OUTPUT_DIR}/test_ai_model_selection.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_selection PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_model_selection")

# test_ai_accounts_dialog - the AI Accounts dialog, offscreen: keys saved to the vault or the
# session and forgotten, the vault's D15 texts, passphrase set and removed, a locked vault unlocked
# with the 0.9.3 key file moved then, Reset behind its confirm, the D10 plain-HTTP warning and
# opt-in, a local model's facts, the per-chat cap, OpenRouter's browser sign-in through its headless
# flow (against a loopback fake), and an accessible name on every control.
add_executable(test_ai_accounts_dialog
    unit/test_ai_accounts_dialog.cpp
)
sak_add_product_resources(test_ai_accounts_dialog)
set_target_properties(test_ai_accounts_dialog PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_accounts_dialog PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_accounts_dialog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_accounts_dialog COMMAND test_ai_accounts_dialog
         -o "${TEST_OUTPUT_DIR}/test_ai_accounts_dialog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_accounts_dialog PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_accounts_dialog")

# test_ai_oauth_loopback - the browser sign-ins' loopback half (plan 4.4): the S256 PKCE pair
# against RFC 7636's example, and the one-shot callback server on 127.0.0.1 driven by real loopback
# requests: the exact path, this sign-in's state, one request taken and every other connection
# dropped, the 8 KiB cap, other methods and repeated parameters refused, a vendor's error quoted
# only as a token, the deadline, close() silent, the page with no script, closed on every path.
add_executable(test_ai_oauth_loopback
    unit/test_ai_oauth_loopback.cpp
)
set_target_properties(test_ai_oauth_loopback PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_oauth_loopback PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_oauth_loopback PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_oauth_loopback COMMAND test_ai_oauth_loopback
         -o "${TEST_OUTPUT_DIR}/test_ai_oauth_loopback.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_oauth_loopback PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_oauth_loopback")

# test_ai_browser_launch - a sign-in page is never opened with S.A.K.'s administrator rights
# (plan 4.4): elevated it goes through the desktop shell only and a shell failure is never retried
# directly; unelevated it opens directly; only https (or http to a loopback address) is opened.
# The three steps are fakes; nothing opens a browser.
add_executable(test_ai_browser_launch
    unit/test_ai_browser_launch.cpp
)
set_target_properties(test_ai_browser_launch PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_browser_launch PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_browser_launch PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_browser_launch COMMAND test_ai_browser_launch
         -o "${TEST_OUTPUT_DIR}/test_ai_browser_launch.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_browser_launch PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_browser_launch")

# test_ai_openrouter_sign_in - OpenRouter's browser sign-in against a loopback fake of its key
# exchange: the authorize address, the code exchanged once with the verifier matching the S256
# challenge and no credential, the key saved in the vault bound to https://openrouter.ai, a
# non-OpenRouter key refused, a refused exchange reported without its body, a browser that does
# not open keeping the address, Cancel silent. Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_openrouter_sign_in
    unit/test_ai_openrouter_sign_in.cpp
    support/oauth_browser.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_openrouter_sign_in PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_openrouter_sign_in PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_openrouter_sign_in PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_openrouter_sign_in COMMAND test_ai_openrouter_sign_in
         -o "${TEST_OUTPUT_DIR}/test_ai_openrouter_sign_in.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_openrouter_sign_in PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_openrouter_sign_in")

# test_ai_id_token - Sign in with ChatGPT's ID token check (plan 4.4) with a fresh CNG test key: the
# account hash only; a changed claim, another key, an unknown or doubled kid, alg none, another
# issuer or audience, expiry and the nonce rules each refused with one plain sentence.
add_executable(test_ai_id_token
    unit/test_ai_id_token.cpp
    support/fake_jwks.h
)
set_target_properties(test_ai_id_token PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_id_token PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_id_token PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_id_token COMMAND test_ai_id_token
         -o "${TEST_OUTPUT_DIR}/test_ai_id_token.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_id_token PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_id_token")

# test_ai_chatgpt_sign_in - Sign in with ChatGPT (D3, R-SIWC-1..8) against a loopback fake issuer
# (discovery, token, JWKS, revocation): registration by S.A.K.'s own name and the issued client
# reused, the code exchange, the ID token verified, the plan scope, another account refused and its
# grant revoked, the token only in the vault, single-flight refresh writing the rotated token first,
# invalid_grant clearing it, sign-out revoking and deleting it, the disclosure first, the unattended
# consent, the plan credential read only by the assistant's turns, and the static checks (no MCP
# server or browser-bridge source reaches the model credentials; no OpenAI image; no password field
# or cookie API in the sign-in sources). Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_chatgpt_sign_in
    unit/test_ai_chatgpt_sign_in.cpp
    support/fake_jwks.h
    support/oauth_browser.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_chatgpt_sign_in PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chatgpt_sign_in PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_chatgpt_sign_in PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_chatgpt_sign_in PRIVATE SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME test_ai_chatgpt_sign_in COMMAND test_ai_chatgpt_sign_in
         -o "${TEST_OUTPUT_DIR}/test_ai_chatgpt_sign_in.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_chatgpt_sign_in PROPERTIES TIMEOUT 180)
message(STATUS "Added unit test: test_ai_chatgpt_sign_in")

# test_ai_chatgpt_plan_route - the ChatGPT plan's route: the Responses wire's plan rules (streamed,
# store false, no max_output_tokens, no previous_response_id), plan errors named from an HTTP body
# and mid-stream (replayed from tests/fixtures/ai_vendors/openai-plan), the usage limit never retried
# and the 503 retried a bounded number of times, the plan's model list, "plan usage", and ModelClient
# refreshing a token inside its window before the turn. Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_chatgpt_plan_route
    unit/test_ai_chatgpt_plan_route.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_chatgpt_plan_route PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chatgpt_plan_route PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_chatgpt_plan_route PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_chatgpt_plan_route PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors")
add_test(NAME test_ai_chatgpt_plan_route COMMAND test_ai_chatgpt_plan_route
         -o "${TEST_OUTPUT_DIR}/test_ai_chatgpt_plan_route.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_chatgpt_plan_route PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_chatgpt_plan_route")

# test_ai_device_code_sign_in - sign-in with a code (RFC 8628) and Azure OpenAI's Entra ID route
# (D4, D16, plan 4.8) against a loopback fake: the code shown and polled at the server's interval,
# slow_down growing the interval, a declined or expired code ending it, a non-https address refused,
# Cancel silent; Azure hidden without a client id, both scopes kept as data, the token in the vault
# bound to the resource and sent as Bearer only without an API key, refresh rotating or clearing it.
# Contract tests only (no Azure credential exists). Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_device_code_sign_in
    unit/test_ai_device_code_sign_in.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_device_code_sign_in PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_device_code_sign_in PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_device_code_sign_in PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_device_code_sign_in COMMAND test_ai_device_code_sign_in
         -o "${TEST_OUTPUT_DIR}/test_ai_device_code_sign_in.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_device_code_sign_in PROPERTIES TIMEOUT 180)
message(STATUS "Added unit test: test_ai_device_code_sign_in")

# test_ai_aws_sigv4 - AWS Signature Version 4 for the Bedrock route (P5) against AWS's published
# SigV4 test suite (awslabs/aws-c-auth aws-signing-test-suite v4), plus Bedrock's double-encoded
# model path, the signed host with a port, a repeated header and the refusals.
add_executable(test_ai_aws_sigv4
    unit/test_ai_aws_sigv4.cpp
)
set_target_properties(test_ai_aws_sigv4 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_aws_sigv4 PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_aws_sigv4 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_aws_sigv4 COMMAND test_ai_aws_sigv4
         -o "${TEST_OUTPUT_DIR}/test_ai_aws_sigv4.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_aws_sigv4 PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_aws_sigv4")

# test_ai_aws_event_stream - AWS's binary event stream (Bedrock ConverseStream): AWS's published
# encoded messages (AWS SDK for Go v2 testdata), both checksums, the bounds, and the events the
# Bedrock wire reads.
add_executable(test_ai_aws_event_stream
    unit/test_ai_aws_event_stream.cpp
)
set_target_properties(test_ai_aws_event_stream PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_aws_event_stream PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_aws_event_stream PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_aws_event_stream COMMAND test_ai_aws_event_stream
         -o "${TEST_OUTPUT_DIR}/test_ai_aws_event_stream.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_aws_event_stream PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_aws_event_stream")

# test_ai_model_wire_bedrock - the Bedrock Converse wire (P5, D16): request bytes, decode of
# fixtures written from AWS's documented shapes (not captures; the row stays fixture:false), the
# event stream through the transport, the fail-closed rules, a Bedrock API key as Bearer and IAM
# Identity Center role credentials signed into the request. Contract tests only (no AWS
# credential exists). Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_model_wire_bedrock
    unit/test_ai_model_wire_bedrock.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_bedrock PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_bedrock PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_wire_bedrock PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_bedrock PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_bedrock COMMAND test_ai_model_wire_bedrock
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_bedrock.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_bedrock PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_model_wire_bedrock")

# test_ai_aws_sso_sign_in - AWS Bedrock by IAM Identity Center's device code (P5, D16) against a
# loopback fake of sso-oidc and the access portal: registration kept and reused, the token in the
# vault, the role credentials in memory only, Logout on sign-out, the refresh rules. Contract tests
# only (no AWS credential exists). Reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_aws_sso_sign_in
    unit/test_ai_aws_sso_sign_in.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_aws_sso_sign_in PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_aws_sso_sign_in PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_aws_sso_sign_in PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_aws_sso_sign_in COMMAND test_ai_aws_sso_sign_in
         -o "${TEST_OUTPUT_DIR}/test_ai_aws_sso_sign_in.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_aws_sso_sign_in PROPERTIES TIMEOUT 180)
message(STATUS "Added unit test: test_ai_aws_sso_sign_in")

# test_ai_responses_payload_golden - the exact Responses request bytes per request shape, written by
# the builder before it moved out of OpenAIResponsesClient (plan 6, "Encode goldens"), now built by
# ResponsesWire; the goldens are files under tests/fixtures/ai_vendors/openai/payload.
add_executable(test_ai_responses_payload_golden
    unit/test_ai_responses_payload_golden.cpp
)
set_target_properties(test_ai_responses_payload_golden PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_responses_payload_golden PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_ai_responses_payload_golden PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_responses_payload_golden PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_responses_payload_golden COMMAND test_ai_responses_payload_golden
         -o "${TEST_OUTPUT_DIR}/test_ai_responses_payload_golden.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_responses_payload_golden PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_responses_payload_golden")

# test_ai_model_wire_responses - the Responses wire (ResponsesWire) against recorded, redacted
# OpenAI captures under tests/fixtures/ai_vendors/openai, and each fail-closed rule on the streamed
# path. Reads the vendor rows from resources/ai.qrc. Pure, no network.
add_executable(test_ai_model_wire_responses
    unit/test_ai_model_wire_responses.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_responses PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_responses PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_model_wire_responses PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_responses PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_responses COMMAND test_ai_model_wire_responses
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_responses.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_responses PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_responses")

# test_ai_model_wire_responses_vendors - the Responses-family vendors beside OpenAI (plan 3, 3.3):
# Meta (store false, no tool_choice, the prefix-digest cache key, Contributor models never offered,
# its recorded answers and 400 refusals), xAI (its recorded streams and error), and Azure OpenAI
# (the request S.A.K. would send to a resource, with no capture, so not offered). Recorded fixtures
# under tests/fixtures/ai_vendors; reads the vendor rows from resources/ai.qrc. Pure, no network.
add_executable(test_ai_model_wire_responses_vendors
    unit/test_ai_model_wire_responses_vendors.cpp
    support/ai_vendor_fixture.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_responses_vendors PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_responses_vendors PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test
)
target_include_directories(test_ai_model_wire_responses_vendors PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_responses_vendors PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_responses_vendors COMMAND test_ai_model_wire_responses_vendors
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_responses_vendors.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_responses_vendors PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_responses_vendors")

# test_ai_model_wire_anthropic - the Anthropic Messages wire (plan 3, 4.6 Anthropic column): the
# pinned version header, max_tokens, the two cache breakpoints, tools with one call at a time,
# thinking only for known efforts, signed thinking replayed exactly, attachments, the recorded
# streams with their usage and cache writes, every fail-closed rule on a changed capture, the
# models list and its facts, ModelClient with the key in x-api-key, and the 529 retry bound
# against loopback servers. Recorded fixtures under tests/fixtures/ai_vendors; the vendor rows
# from resources/ai.qrc. The retry case waits about 6 s on its server's 529s.
add_executable(test_ai_model_wire_anthropic
    unit/test_ai_model_wire_anthropic.cpp
    support/ai_vendor_fixture.h
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_anthropic PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_anthropic PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_wire_anthropic PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_anthropic PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_anthropic COMMAND test_ai_model_wire_anthropic
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_anthropic.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_anthropic PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_anthropic")

# test_ai_model_wire_gemini - the Gemini generateContent wire (plan 3, 4.6 Gemini column): the
# path with the model (refused when the name could change it), the schema subset, thinkingLevel
# only for known efforts, thought signatures replayed on their calls, several calls in one
# answer kept in order, the recorded streams with their usage, every fail-closed rule on a
# changed capture, the models list, and ModelClient with the key in x-goog-api-key against a
# loopback server. Recorded fixtures under tests/fixtures/ai_vendors; reads resources/ai.qrc.
add_executable(test_ai_model_wire_gemini
    unit/test_ai_model_wire_gemini.cpp
    support/ai_vendor_fixture.h
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_gemini PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_gemini PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_wire_gemini PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_gemini PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_gemini COMMAND test_ai_model_wire_gemini
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_gemini.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_gemini PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_gemini")

# test_ai_model_wire_ollama - Ollama's native /api/chat wire (plan 3): num_ctx from the context
# the model runs with (refused when unknown), calls replayed as objects and results by name, the
# recorded JSON-line streams with their usage and thinking, every fail-closed rule on a changed
# capture, /api/tags and its tools capability, and ModelClient over JSON lines against a loopback
# server. Recorded fixtures under tests/fixtures/ai_vendors; reads resources/ai.qrc.
add_executable(test_ai_model_wire_ollama
    unit/test_ai_model_wire_ollama.cpp
    support/ai_vendor_fixture.h
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_ollama PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_ollama PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_wire_ollama PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_ollama PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_ollama COMMAND test_ai_model_wire_ollama
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_ollama.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_ollama PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_ollama")

# test_ai_model_wire_chat - the Chat Completions wire (plan 3, 4.6 Chat column): request bytes and
# headers per vendor (OpenRouter's routing and attribution, Mistral's call ids, tool choice and the
# parallel flag, reasoning only for known efforts, the output cap), recorded streams of OpenRouter,
# Mistral, DeepSeek, Groq, LM Studio and llama.cpp with their usage and cache, every fail-closed
# rule on a changed capture, and ModelClient against loopback servers. Recorded fixtures under
# tests/fixtures/ai_vendors; reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_model_wire_chat
    unit/test_ai_model_wire_chat.cpp
    support/ai_vendor_fixture.h
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_chat PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_chat PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_wire_chat PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_chat PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_chat COMMAND test_ai_model_wire_chat
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_chat.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_chat PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_chat")

# test_ai_model_wire_zai - Z.ai GLM on the Chat Completions wire (plan D14, P2c): its row (the
# OpenAI-compatible endpoint only, its terms), its request form against the recorded requests,
# reasoning_content sent back only to the model that wrote it with preserved thinking, the
# thinking switch only where a model lets it, GLM-5.2's effort names by exact id, the recorded
# streams and whole bodies, the fail-closed rules on its captures, its usage and balance codes
# never retried, and ModelClient against a loopback server. Recorded fixtures under
# tests/fixtures/ai_vendors/zai; reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_model_wire_zai
    unit/test_ai_model_wire_zai.cpp
    support/ai_vendor_fixture.h
    support/loopback_http_server.h
    support/loopback_model_vendor.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_wire_zai PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_wire_zai PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_wire_zai PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_wire_zai PRIVATE
    SAK_AI_VENDOR_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_vendors"
)
add_test(NAME test_ai_model_wire_zai COMMAND test_ai_model_wire_zai
         -o "${TEST_OUTPUT_DIR}/test_ai_model_wire_zai.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_wire_zai PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_wire_zai")

# test_ai_live_run - the capped live run's guards (plan 6, D14; support/ai_live_run.cpp) against a
# scripted loopback vendor with fake keys: a vendor whose key variable is unset is not run and
# nothing is sent, a key of no known shape is refused before sending, a clean run writes its
# captures and record with the credential "<redacted>", the request, settled and uncertain
# allowances end a vendor, a charge above its reservation stops the whole run, an answer with no
# usage keeps its reservation as uncertain, a capture holding the key is not written, a refused 2xx
# answer is a contract contradiction, list prices are exact, the key reaches its requests through
# the key vault (deleted after) and every billed request goes under the chat's default cap. No
# network beyond 127.0.0.1.
add_executable(test_ai_live_run
    unit/test_ai_live_run.cpp
    support/ai_live_run.cpp
    support/ai_live_run.h
    support/loopback_http_server.h
    support/loopback_model_vendor.h
)
set_target_properties(test_ai_live_run PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_live_run PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_live_run PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_live_run COMMAND test_ai_live_run
         -o "${TEST_OUTPUT_DIR}/test_ai_live_run.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_live_run PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_live_run")

# test_ai_live_vendors - THE CAPPED LIVE RUN (plan 6, D9 and D14): OpenAI, Anthropic, Z.ai,
# OpenRouter, Gemini and Meta through the product's ModelClient with the owner's temporary keys,
# read from the files SAK_LIVE_<VENDOR>_KEY_FILE name; the record and captures go to
# SAK_LIVE_RUN_DIR. Label live-ai only (the label block below): never in T2, the nightly or any
# other label filter; scripts/run_ai_live_vendors.ps1 runs it on a test PC and deletes the key
# files after. With no variable set it sends nothing and reports every vendor "not run".
add_executable(test_ai_live_vendors
    unit/test_ai_live_vendors.cpp
    support/ai_live_run.cpp
    support/ai_live_run.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_live_vendors PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_live_vendors PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_live_vendors PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_live_vendors COMMAND test_ai_live_vendors
         -o "${TEST_OUTPUT_DIR}/test_ai_live_vendors.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# Six vendors, each a handful of calls under ModelTransport's own deadlines (300 s at most for a
# stream that goes quiet): an hour bounds a run that hangs, and nothing runs beside it.
set_tests_properties(test_ai_live_vendors PROPERTIES TIMEOUT 3600 RUN_SERIAL TRUE)
message(STATUS "Added unit test: test_ai_live_vendors")

# test_ai_compaction_eval_live - THE PAIRED AUTO-COMPACTION EVALUATION (plan F1, H7) against real
# vendors with the coordinator's capped TEST keys (SAK_LIVE_<VENDOR>_KEY_FILE), the pairs to run in
# SAK_LIVE_EVAL_RUNS ("vendor:model,..."), the reports into SAK_LIVE_RUN_DIR. Label live-ai only:
# never in T2, the nightly or any other label filter. With SAK_LIVE_EVAL_RUNS unset it sends
# nothing and skips.
add_executable(test_ai_compaction_eval_live
    unit/test_ai_compaction_eval_live.cpp
    support/ai_compaction_eval.cpp
    support/ai_compaction_eval.h
    support/ai_compaction_eval_run.cpp
    support/ai_compaction_eval_run.h
    support/ai_compaction_eval_tasks.cpp
    support/ai_compaction_eval_tasks.h
    support/ai_live_run.cpp
    support/ai_live_run.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_compaction_eval_live PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_compaction_eval_live PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_compaction_eval_live PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_compaction_eval_live COMMAND test_ai_compaction_eval_live
         -o "${TEST_OUTPUT_DIR}/test_ai_compaction_eval_live.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# Sixteen tasks on two arms per pair, each turn under ModelTransport's own deadlines: six hours
# bound a run that hangs, and nothing runs beside it. QtTest's own per-function watchdog (300 s by
# default) is raised to just under that, or it ends the first pair long before (the first live run,
# 2026-12-01).
set_tests_properties(test_ai_compaction_eval_live PROPERTIES TIMEOUT 21600 RUN_SERIAL TRUE
    ENVIRONMENT "QTEST_FUNCTION_TIMEOUT=21000000")
message(STATUS "Added unit test: test_ai_compaction_eval_live")

# test_ai_model_transport - ModelTransport against scripted HTTP servers on 127.0.0.1
# (support/loopback_http_server.h): retries per the vendor's quirks, Retry-After, quota and
# definite refusals never retried, the bounded and idle deadlines, body and stream caps, and the
# credential never reaching another origin. Reads the vendor rows from resources/ai.qrc. The
# longest case waits about 4 s on a stalled server.
add_executable(test_ai_model_transport
    unit/test_ai_model_transport.cpp
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_transport PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_transport PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_transport PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_transport COMMAND test_ai_model_transport
         -o "${TEST_OUTPUT_DIR}/test_ai_model_transport.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_transport PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_model_transport")

# test_ai_model_endpoint - where model requests go (plan 4.3) and the plain-HTTP gate of owner
# decision D10 (plan 4.6a): loopback HTTP without asking, a LAN server only with the opt-in for its
# exact origin, no key bound to a refused endpoint, Azure's origin from its resource, the settings
# in data/config written without following a link (junction canary), and a keyless local server
# asked without a credential header (a loopback server records the request). Reads the vendor
# rows from resources/ai.qrc.
add_executable(test_ai_model_endpoint
    unit/test_ai_model_endpoint.cpp
    support/loopback_http_server.h
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_endpoint PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_endpoint PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_endpoint PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_endpoint COMMAND test_ai_model_endpoint
         -o "${TEST_OUTPUT_DIR}/test_ai_model_endpoint.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_endpoint PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_endpoint")

# test_ai_model_capability - model capability records (plan 4.1, 4.5): source ranking, and the
# AI Assistant panel's former context-window table, now catalog data, checked against that table
# for every prefix it named. Reads the vendor rows from resources/ai.qrc. Pure, no network.
add_executable(test_ai_model_capability
    unit/test_ai_model_capability.cpp
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_capability PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_capability PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_model_capability PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_capability COMMAND test_ai_model_capability
         -o "${TEST_OUTPUT_DIR}/test_ai_model_capability.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_capability PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_model_capability")

# test_ai_turn_history - TurnHistoryStore (plan 4.2): turns.jsonl written without following a link
# (junction canary) and redacted as the transcript is, and the history replayed to a vendor that
# keeps no conversation (reasoning only to the same vendor and model, calls only with outputs),
# through ResponsesWire. Pure, no network.
add_executable(test_ai_turn_history
    unit/test_ai_turn_history.cpp
)
set_target_properties(test_ai_turn_history PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_turn_history PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_turn_history PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_turn_history COMMAND test_ai_turn_history
         -o "${TEST_OUTPUT_DIR}/test_ai_turn_history.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_turn_history PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_turn_history")

# test_ai_multi_vendor_model_client - the subagents' synchronous model client over ModelClient: the
# worker-thread rules (OAI-1: a failed thread start returns at once; cancellation outranks it),
# untrusted context as user-role messages, the route and credential, and a turn continued after
# its tool calls by previous_response_id or, for a vendor that keeps no conversation, by replaying
# the turn (loopback servers). Compiles the client with SAK_AI_TEST_HOOKS for its thread starter.
add_executable(test_ai_multi_vendor_model_client
    unit/test_ai_multi_vendor_model_client.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_multi_vendor_model_client.cpp"
)
set_target_properties(test_ai_multi_vendor_model_client PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_multi_vendor_model_client PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_ai_multi_vendor_model_client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_multi_vendor_model_client PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_multi_vendor_model_client COMMAND test_ai_multi_vendor_model_client
         -o "${TEST_OUTPUT_DIR}/test_ai_multi_vendor_model_client.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_multi_vendor_model_client PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_multi_vendor_model_client")

add_executable(test_ai_provider_registry
    unit/test_ai_provider_registry.cpp
    ${SAK_AI_PROVIDER_REGISTRY_TEST_HOOK_SOURCES}
    ../resources/ai.qrc
)
set_target_properties(test_ai_provider_registry PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_provider_registry PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_provider_registry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_provider_registry PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_provider_registry COMMAND test_ai_provider_registry
         -o "${TEST_OUTPUT_DIR}/test_ai_provider_registry.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_provider_registry")

add_executable(test_ai_prompt_assembler
    unit/test_ai_prompt_assembler.cpp
)
set_target_properties(test_ai_prompt_assembler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_prompt_assembler PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_prompt_assembler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_prompt_assembler COMMAND test_ai_prompt_assembler
         -o "${TEST_OUTPUT_DIR}/test_ai_prompt_assembler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_prompt_assembler")

if(SAK_ENABLE_AI_ASSISTANT)
    # The panel's off-GUI-thread tool dispatch is certified against the real AiAssistantPanel
    # and the headless app-action surface it drives, linked from the product libraries.
    # Coverage scope: the read-only ops and the async workers (search, organize, duplicate
    # finding, network probes, benchmarks) run through the AsyncActionInvocation bridge. Ops that
    # need admin or would change the host -- partition apply, image flash, adapter DHCP and
    # enable/disable/rename, UWP uninstall -- are covered through their pure guards and gating and
    # are never executed. Every software.clean_leftovers item fed here is one the
    # leftover_cleanup_guard.h screen refuses, so CleanupWorker never runs and the suite has no
    # destructive side effect. Host-dependent enumerations (mail profiles, WLAN profiles, PST
    # contents) are covered by their op-layer shape, and the benchmark execution itself is
    # covered by the dedicated worker tests.
    add_executable(test_ai_assistant_panel_tool_dispatch
        unit/test_ai_assistant_panel_tool_dispatch.cpp
        ${SAK_AI_CONVERSATION_STORE_TEST_HOOK_SOURCES}
        ${SAK_AI_PANEL_TEST_HOOK_SOURCES}
        ${SAK_CORE_READONLY_ACTIONS_TEST_HOOK_SOURCES}
        # Stub the raw/image-filesystem bridge so the whole APFS/HFS+/ext driver stays out of
        # this test link: search and duplicate finding run with use_file_system_target=false,
        # so their bridge path is never taken.
        ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
    )
    sak_add_product_resources(test_ai_assistant_panel_tool_dispatch)
    set_target_properties(test_ai_assistant_panel_tool_dispatch PROPERTIES
        AUTOMOC ON
        AUTOUIC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_compile_definitions(test_ai_assistant_panel_tool_dispatch PRIVATE
        SAK_ENABLE_AI_ASSISTANT=$<BOOL:${SAK_ENABLE_AI_ASSISTANT}>
    )
    # This one file passes the object format's section limit in Debug (C1128), which stopped the
    # nightly's Debug build. Release's optimizer folds enough sections to stay under it.
    target_compile_options(test_ai_assistant_panel_tool_dispatch PRIVATE $<$<CONFIG:Debug>:/bigobj>)
    target_link_libraries(test_ai_assistant_panel_tool_dispatch PRIVATE
        sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::CorePrivate Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::Xml
        Qt6::Test Threads::Threads ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA sak_lzfse
        ${PLATFORM_LIBS}
    )
    # No /NODEFAULTLIB CRT suppression here either; see the note in the root
    # CMakeLists. The CRT coherence check makes the conflict impossible to
    # configure rather than something to silence per target.
    target_include_directories(test_ai_assistant_panel_tool_dispatch PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/src/third_party/qrcodegen
    )
    target_compile_definitions(test_ai_assistant_panel_tool_dispatch PRIVATE SAK_AI_TEST_HOOKS
        SAK_CORE_TEST_HOOKS)
    add_test(NAME test_ai_assistant_panel_tool_dispatch
             COMMAND test_ai_assistant_panel_tool_dispatch
             -o "${TEST_OUTPUT_DIR}/test_ai_assistant_panel_tool_dispatch.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    # Measured on testpc2 (2026-11-20): 71 s alone and 65 s inside T2 at -j 3, since its leftover-scan
    # case runs against a stand-in (it took 142 s alone while that case scanned the real PC, and
    # overran 300 s in loaded T2 runs). 300 s is over four times the time alone.
    set_tests_properties(test_ai_assistant_panel_tool_dispatch PROPERTIES TIMEOUT 300)
    message(STATUS "Added unit test: test_ai_assistant_panel_tool_dispatch")
endif()

add_executable(test_ai_async_tool_runner
    unit/test_ai_async_tool_runner.cpp
)
set_target_properties(test_ai_async_tool_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_async_tool_runner PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test
)
target_include_directories(test_ai_async_tool_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_async_tool_runner COMMAND test_ai_async_tool_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_async_tool_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_async_tool_runner")

add_executable(test_ai_tool_health_ledger
    unit/test_ai_tool_health_ledger.cpp
)
set_target_properties(test_ai_tool_health_ledger PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_health_ledger PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test
)
target_include_directories(test_ai_tool_health_ledger PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_health_ledger COMMAND test_ai_tool_health_ledger
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_health_ledger.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_health_ledger")

add_executable(test_follow_scroll_controller
    unit/test_follow_scroll_controller.cpp
)
set_target_properties(test_follow_scroll_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_follow_scroll_controller PRIVATE
    sak_gui
    Qt6::Core Qt6::Widgets Qt6::Test
)
target_include_directories(test_follow_scroll_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_follow_scroll_controller COMMAND test_follow_scroll_controller
         -o "${TEST_OUTPUT_DIR}/test_follow_scroll_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_follow_scroll_controller")

add_executable(test_splash_screen
    unit/test_splash_screen.cpp
)
set_target_properties(test_splash_screen PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_splash_screen PRIVATE
    sak_gui
    Qt6::Core Qt6::Widgets Qt6::Test
)
target_include_directories(test_splash_screen PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_splash_screen COMMAND test_splash_screen
         -o "${TEST_OUTPUT_DIR}/test_splash_screen.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_splash_screen")

add_executable(test_ai_transcript_view
    unit/test_ai_transcript_view.cpp
    ../resources/icons.qrc
)
set_target_properties(test_ai_transcript_view PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_transcript_view PRIVATE
    sak_gui
    Qt6::Core Qt6::Widgets Qt6::Test
)
target_include_directories(test_ai_transcript_view PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_transcript_view COMMAND test_ai_transcript_view
         -o "${TEST_OUTPUT_DIR}/test_ai_transcript_view.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_transcript_view")

add_executable(test_view_empty_state
    unit/test_view_empty_state.cpp
)
set_target_properties(test_view_empty_state PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_view_empty_state PRIVATE
    sak_gui
    Qt6::Core Qt6::Widgets Qt6::Test
)
target_include_directories(test_view_empty_state PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_view_empty_state COMMAND test_view_empty_state
         -o "${TEST_OUTPUT_DIR}/test_view_empty_state.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_view_empty_state")

add_executable(test_crash_reporter
    unit/test_crash_reporter.cpp
)
set_target_properties(test_crash_reporter PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_crash_reporter PRIVATE
    sak_core
    Qt6::Core Qt6::Test
)
target_link_libraries(test_crash_reporter PRIVATE dbghelp)
target_include_directories(test_crash_reporter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_crash_reporter COMMAND test_crash_reporter
         -o "${TEST_OUTPUT_DIR}/test_crash_reporter.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_crash_reporter")

# test_fuzz_email_sanitizer - deterministic mutation-fuzz of the untrusted-email
# HTML sanitizer (G14-6/G14-12). Header-only sanitizer + reusable fuzz core; no
# extra link deps beyond QtCore/QtTest.
add_executable(test_fuzz_email_sanitizer
    unit/test_fuzz_email_sanitizer.cpp
    ../include/sak/email_html_sanitizer.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_email_sanitizer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_email_sanitizer PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_fuzz_email_sanitizer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_email_sanitizer COMMAND test_fuzz_email_sanitizer
         -o "${TEST_OUTPUT_DIR}/test_fuzz_email_sanitizer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_email_sanitizer")

# test_fuzz_pst_parser - deterministic mutation-fuzz of the PST/OST binary parser
# through the real open() path (G14-5). Mirrors test_pst_parser's link set.
add_executable(test_fuzz_pst_parser
    unit/test_fuzz_pst_parser.cpp
    fuzz/fuzz_harness.h
    support/pst_fixture.h
)
set_target_properties(test_fuzz_pst_parser PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_pst_parser PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_pst_parser PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_pst_parser COMMAND test_fuzz_pst_parser
         -o "${TEST_OUTPUT_DIR}/test_fuzz_pst_parser.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_pst_parser")

# test_fuzz_pst_structure - structure-aware mutation-fuzz of the PST LTP accept path
# (G14-5 depth): mutates one region body of the openable store and re-stamps its trailer
# so the file stays integral, driving the deep BTree/heap/property code the plain fuzz
# (which breaks a CRC and rejects at the first gate) cannot reach. Same link set.
add_executable(test_fuzz_pst_structure
    unit/test_fuzz_pst_structure.cpp
    fuzz/fuzz_harness.h
    support/pst_fixture.h
)
set_target_properties(test_fuzz_pst_structure PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_pst_structure PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_pst_structure PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_pst_structure COMMAND test_fuzz_pst_structure
         -o "${TEST_OUTPUT_DIR}/test_fuzz_pst_structure.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_pst_structure")

# test_fuzz_decompressor - deterministic mutation-fuzz of the streaming archive decompressors
# (gzip / bzip2 / xz) through the real DecompressorFactory -> open() -> read() pipeline (G14-10).
# Asserts no crash/hang, that the decompression-bomb cap holds, and that terminal failure sticks.
# Mirrors test_streaming_decompressor's link set.
add_executable(test_fuzz_decompressor
    unit/test_fuzz_decompressor.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_decompressor PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_decompressor PRIVATE
    sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_decompressor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_decompressor COMMAND test_fuzz_decompressor
         -o "${TEST_OUTPUT_DIR}/test_fuzz_decompressor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_decompressor")

# test_fuzz_mcp_framing - deterministic mutation-fuzz of the two byte-framed control-
# bridge transports (G14-12): Chrome native-messaging frames (parseFrame, needs
# native_messaging.cpp) and the MCP stdio JSON-RPC line (parseJsonLine, header-only).
add_executable(test_fuzz_mcp_framing
    unit/test_fuzz_mcp_framing.cpp
    ../include/sak/ai/ai_mcp_jsonrpc.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_mcp_framing PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_mcp_framing PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test
)
target_include_directories(test_fuzz_mcp_framing PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_mcp_framing COMMAND test_fuzz_mcp_framing
         -o "${TEST_OUTPUT_DIR}/test_fuzz_mcp_framing.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_mcp_framing")

# test_fuzz_command_classifier - property-fuzz of the AI command risk classifier
# (G14-18): a catastrophic command stays catastrophic under every shell-transparent
# obfuscation (intra-word carets/backticks, exe suffixes, case), and a benign command
# never becomes catastrophic. Guards the "fo^rmat C:" shipped-bug class.
add_executable(test_fuzz_command_classifier
    unit/test_fuzz_command_classifier.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_command_classifier PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_command_classifier PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_fuzz_command_classifier PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_command_classifier COMMAND test_fuzz_command_classifier
         -o "${TEST_OUTPUT_DIR}/test_fuzz_command_classifier.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_command_classifier")

# test_fuzz_mbox_headers - deterministic mutation-fuzz of the RFC 5322 header parser
# (G14-6). Header-only pure seam (sak/mbox_header_parser.h), no extra link deps.
add_executable(test_fuzz_mbox_headers
    unit/test_fuzz_mbox_headers.cpp
    ../include/sak/mbox_header_parser.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_mbox_headers PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_mbox_headers PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_fuzz_mbox_headers PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_mbox_headers COMMAND test_fuzz_mbox_headers
         -o "${TEST_OUTPUT_DIR}/test_fuzz_mbox_headers.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_mbox_headers")

# test_fuzz_mbox_transfer_decoder - deterministic mutation-fuzz of the MIME
# Content-Transfer-Encoding decoders (G14-6): strict base64 (fail-closed) and lenient
# quoted-printable. Header-only pure seam (sak/mbox_transfer_decoder.h), no extra link.
add_executable(test_fuzz_mbox_transfer_decoder
    unit/test_fuzz_mbox_transfer_decoder.cpp
    ../include/sak/mbox_transfer_decoder.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_mbox_transfer_decoder PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_mbox_transfer_decoder PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_fuzz_mbox_transfer_decoder PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_mbox_transfer_decoder COMMAND test_fuzz_mbox_transfer_decoder
         -o "${TEST_OUTPUT_DIR}/test_fuzz_mbox_transfer_decoder.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_mbox_transfer_decoder")

# test_fuzz_iso_analyzer - deterministic mutation-fuzz of the ISO 9660 / El Torito / UDF
# volume-descriptor parser via the IsoAnalyzer::analyzeDevice byte-in seam (G14).
add_executable(test_fuzz_iso_analyzer
    unit/test_fuzz_iso_analyzer.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_iso_analyzer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_iso_analyzer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_iso_analyzer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_iso_analyzer COMMAND test_fuzz_iso_analyzer
         -o "${TEST_OUTPUT_DIR}/test_fuzz_iso_analyzer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_iso_analyzer")

# test_fuzz_ext_reader - deterministic mutation-fuzz of the read-only ext2/3/4 file browser
# (G14-9) through the real listDirectoryFromImage() / readFileFromImage() entry points. Asserts
# no crash/hang, fail-closed-with-a-blocker, bounded listings, and bounded reads. Reuses the
# shared ext image builder in tests/support/ext_fixture.h.
add_executable(test_fuzz_ext_reader
    unit/test_fuzz_ext_reader.cpp
    ../include/sak/partition_export_containment.h
    support/byte_writer.h
    support/ext_fixture.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_ext_reader PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_ext_reader PRIVATE
    sak_partition_fs
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_ext_reader PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_ext_reader COMMAND test_fuzz_ext_reader
         -o "${TEST_OUTPUT_DIR}/test_fuzz_ext_reader.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_ext_reader")

# test_fuzz_fs_detector - deterministic mutation-fuzz of the raw file-system signature detector,
# the untrusted-bytes gate that runs before any reader (FAT/exFAT/NTFS/ext/HFS+/APFS/...). Asserts
# no crash/hang across the three call shapes, determinism (pure function), and non-empty family.
add_executable(test_fuzz_fs_detector
    unit/test_fuzz_fs_detector.cpp
    support/byte_writer.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_fs_detector PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_fs_detector PRIVATE
    sak_partition_fs
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_fs_detector PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_fs_detector COMMAND test_fuzz_fs_detector
         -o "${TEST_OUTPUT_DIR}/test_fuzz_fs_detector.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_fs_detector")

# test_fuzz_install_script - deterministic mutation-fuzz of the Chocolatey install-script parser.
# The script text comes from third-party packages and the parser is regex-heavy, so this asserts
# no crash/hang (ReDoS), determinism, and non-negative resource line numbers over mutated scripts.
add_executable(test_fuzz_install_script
    unit/test_fuzz_install_script.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_install_script PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_install_script PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_install_script PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_install_script COMMAND test_fuzz_install_script
         -o "${TEST_OUTPUT_DIR}/test_fuzz_install_script.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_install_script")

# test_fuzz_hfs_reader - deterministic mutation-fuzz of the read-only HFS+ file browser (G14-8)
# through the real listDirectoryFromImage() / readFileFromImage() entry points. Asserts no
# crash/hang, fail-closed-with-a-blocker, bounded listings, and bounded reads. Reuses the shared
# HFS image builder in tests/support/hfs_fixture.h.
add_executable(test_fuzz_hfs_reader
    unit/test_fuzz_hfs_reader.cpp
    ../include/sak/partition_export_containment.h
    support/byte_writer.h
    support/hfs_fixture.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_hfs_reader PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_hfs_reader PRIVATE
    sak_partition_fs
    Qt6::Core Qt6::Test sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_hfs_reader PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_hfs_reader COMMAND test_fuzz_hfs_reader
         -o "${TEST_OUTPUT_DIR}/test_fuzz_hfs_reader.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_hfs_reader")

# test_bounded_inflate - inflateZlibExactly, the one zlib decode the APFS and HFS+ decmpfs readers
# and the PST 4K block reader share: exact size, refusal past it, and a 64 MiB bomb that declares
# 4 KiB decoded without one allocation of 1 MiB or more.
add_executable(test_bounded_inflate
    unit/test_bounded_inflate.cpp
    support/large_allocation_counter.h
)
set_target_properties(test_bounded_inflate PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_bounded_inflate PRIVATE
    sak_partition_fs
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_bounded_inflate PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_bounded_inflate COMMAND test_bounded_inflate
         -o "${TEST_OUTPUT_DIR}/test_bounded_inflate.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_bounded_inflate")

# test_fuzz_apfs_reader - deterministic mutation-fuzz of the read-only APFS container reader
# (G14-7). An APFS container has a 64 MiB floor, so instead of whole-buffer mutation the harness
# builds one genuine walkable container with the real writer and overlays a mutated front window
# (nx_superblock + checkpoint + object map) onto its head each iteration. Asserts no crash/hang,
# fail-closed-with-a-blocker, bounded listings, and bounded reads.
add_executable(test_fuzz_apfs_reader
    unit/test_fuzz_apfs_reader.cpp
    ../include/sak/partition_export_containment.h
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_apfs_reader PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_apfs_reader PRIVATE
    sak_partition_fs
    Qt6::Core Qt6::Test sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_apfs_reader PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_apfs_reader COMMAND test_fuzz_apfs_reader
         -o "${TEST_OUTPUT_DIR}/test_fuzz_apfs_reader.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# Measured on testpc2: 25 s serial on a quiet machine (Wave 69); 52 s alone with the machine 73-96%
# busy, and over 75 s at -j 2 beside another suite (T2 r6, which the old 75 s bound failed). 300 s
# is about 6x the loaded run alone, so a hang still fails in minutes, not at the 1500 s default.
set_tests_properties(test_fuzz_apfs_reader PROPERTIES TIMEOUT 300)
message(STATUS "Added unit test: test_fuzz_apfs_reader")

# test_fuzz_nuget_version_range - deterministic mutation-fuzz of the NuGet version / version-range
# parsers, which consume version strings from third-party package metadata. Asserts no crash/hang,
# determinism, the fail-closed contract (an invalid range satisfies nothing), and that
# selectHighestSatisfying only returns a satisfying version.
add_executable(test_fuzz_nuget_version_range
    unit/test_fuzz_nuget_version_range.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_nuget_version_range PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_nuget_version_range PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_nuget_version_range PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_nuget_version_range COMMAND test_fuzz_nuget_version_range
         -o "${TEST_OUTPUT_DIR}/test_fuzz_nuget_version_range.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_nuget_version_range")

# test_fuzz_backup_codec - deterministic mutation-fuzz of the backup-file container decoder. The
# container carries a magic header, a zlib layer, and an AES-GCM layer; the decoder is fail-closed
# (staged plaintext is renamed into place only after the tag verifies). Asserts no crash/hang, that
# the metadata classify never crashes, that a rejected container leaves no destination file, and
# determinism. Mirrors test_backup_file_codec's link set.
add_executable(test_fuzz_backup_codec
    unit/test_fuzz_backup_codec.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_backup_codec PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_backup_codec PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_backup_codec PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_backup_codec COMMAND test_fuzz_backup_codec
         -o "${TEST_OUTPUT_DIR}/test_fuzz_backup_codec.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# About 3x the measured 127 s (Wave 69 serial run). Over the 60 s T2 fuzz budget, so it is
# labeled fuzz-extended (T4) in the label block at the end of this file.
set_tests_properties(test_fuzz_backup_codec PROPERTIES TIMEOUT 380)
message(STATUS "Added unit test: test_fuzz_backup_codec")

# test_fuzz_uup_manifest_guard - deterministic mutation-fuzz of the UUP-dump aria2 manifest-entry
# guard. The UUP dump JSON API is a third-party service; its fileName/url/sha1 fields are serialized
# into an aria2 input manifest, so isSafeAria2FileEntry()/isValidSha256() are the injection boundary.
# Asserts no crash/hang, determinism, that the guard agrees with an independent oracle, and above all
# that an oracle-unsafe field is NEVER accepted. Mirrors test_uup_dump_api's link set.
add_executable(test_fuzz_uup_manifest_guard
    unit/test_fuzz_uup_manifest_guard.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_uup_manifest_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_uup_manifest_guard PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_uup_manifest_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_uup_manifest_guard COMMAND test_fuzz_uup_manifest_guard
         -o "${TEST_OUTPUT_DIR}/test_fuzz_uup_manifest_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_uup_manifest_guard")

# test_fuzz_smart_report - deterministic mutation-fuzz of the smartctl JSON health-report parser.
# smartctl output for a failing/corrupt drive is untrusted input; the parser's central contract is
# fail-closed (a data-less payload must resolve to Unknown health, never read as a clean drive).
# parseAndAssessForTesting() runs the whole parse->assess->recommend pipeline over raw bytes. Asserts
# no crash/hang, determinism, the Unknown-IFF-no-signal equivalence, that FAILED is always Critical,
# and that a recommendation is always produced. Mirrors test_smart_disk_analyzer's link set.
add_executable(test_fuzz_smart_report
    unit/test_fuzz_smart_report.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_smart_report PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_smart_report PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_smart_report PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_smart_report COMMAND test_fuzz_smart_report
         -o "${TEST_OUTPUT_DIR}/test_fuzz_smart_report.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_smart_report")

# test_fuzz_ai_response - deterministic mutation-fuzz of the OpenAI Responses reply parser. The HTTP
# response body is untrusted, and the function_calls parseResponseObject extracts are dispatched to
# real tools, so the contract is fail-closed: a broken tool call poisons the whole response, a
# terminal/non-success status yields nothing, and bad JSON / an API-error envelope yields nothing.
# Asserts no crash/hang, determinism, that every returned call is structurally complete, and an
# independent oracle that a must-be-empty response never surfaces a usable field. Mirrors
# test_openai_responses_client's link set.
add_executable(test_fuzz_ai_response
    unit/test_fuzz_ai_response.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_ai_response PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_ai_response PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_ai_response PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_ai_response COMMAND test_fuzz_ai_response
         -o "${TEST_OUTPUT_DIR}/test_fuzz_ai_response.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_ai_response")

# test_fuzz_mbox_container - deterministic mutation-fuzz of the MBOX container splitter + full read
# pipeline. The header parser and MIME transfer decoder are already fuzzed as pure seams; this covers
# the part that only exists behind an open file: the "From " separator scan (buildMessageIndex/
# isFromLine), the per-message boundary math (readRawMessage), and the recursive MIME walk with its
# part/depth caps. Writes each mutated input to a temp file and drives open->index->read. Asserts no
# crash/hang, determinism, open-implies-at-least-one-message, and well-formed reads. Mirrors
# test_mbox_parser's link set.
add_executable(test_fuzz_mbox_container
    unit/test_fuzz_mbox_container.cpp
    fuzz/fuzz_harness.h
)
set_target_properties(test_fuzz_mbox_container PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_mbox_container PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_fuzz_mbox_container PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_fuzz_mbox_container COMMAND test_fuzz_mbox_container
         -o "${TEST_OUTPUT_DIR}/test_fuzz_mbox_container.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fuzz_mbox_container")

add_executable(test_ai_provider_gateway
    unit/test_ai_provider_gateway.cpp
    ${SAK_AI_PROVIDER_REGISTRY_TEST_HOOK_SOURCES}
)
set_target_properties(test_ai_provider_gateway PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_provider_gateway PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Network Qt6::Test
)
target_include_directories(test_ai_provider_gateway PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_provider_gateway PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_provider_gateway COMMAND test_ai_provider_gateway
         -o "${TEST_OUTPUT_DIR}/test_ai_provider_gateway.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_provider_gateway")

# test_win32_mcp_dialog_choice --- pure, deterministic coverage of the dismiss_dialog button
# selection: affirmative ranking, never-Cancel safety, lone-nameless fallback, explicit override.
# No Win32/UIA -- the logic is a pure function seam, so it runs on any platform.
add_executable(test_win32_mcp_dialog_choice
    unit/test_win32_mcp_dialog_choice.cpp
)
set_target_properties(test_win32_mcp_dialog_choice PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_win32_mcp_dialog_choice PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_win32_mcp_dialog_choice PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_win32_mcp_dialog_choice COMMAND test_win32_mcp_dialog_choice
         -o "${TEST_OUTPUT_DIR}/test_win32_mcp_dialog_choice.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_win32_mcp_dialog_choice")

# test_win32_mcp_text_match --- pure, deterministic coverage of the OCR whole-word matcher that
# click_text/find_text/wait_for_text rely on: whole-word (so "OK" != "cookies", "Scan" !=
# "Scanning"), consecutive same-line phrase runs, exact-over-substring + standalone-over-sentence
# ranking, and the opt-in contains fallback. No WinRT OCR -- the matcher is a pure function seam.
add_executable(test_win32_mcp_text_match
    unit/test_win32_mcp_text_match.cpp
)
set_target_properties(test_win32_mcp_text_match PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_win32_mcp_text_match PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_win32_mcp_text_match PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_win32_mcp_text_match COMMAND test_win32_mcp_text_match
         -o "${TEST_OUTPUT_DIR}/test_win32_mcp_text_match.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_win32_mcp_text_match")

# test_win32_mcp_key_chord --- deterministic coverage of the send_keys chord parser: correct VK
# mapping, multiple modifiers, named/single keys, and refusal of an unknown modifier or main key so
# the assistant never injects an unintended keystroke. Windows-only (the parser maps to Win32 VKs).
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_win32_mcp_key_chord.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_win32_mcp_key_chord.cpp")
endif()
    add_executable(test_win32_mcp_key_chord
        unit/test_win32_mcp_key_chord.cpp
    )
    set_target_properties(test_win32_mcp_key_chord PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_win32_mcp_key_chord PRIVATE
        sak_win32mcp
        Qt6::Core Qt6::Test ${PLATFORM_LIBS}
    )
    target_include_directories(test_win32_mcp_key_chord PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_win32_mcp_key_chord COMMAND test_win32_mcp_key_chord
             -o "${TEST_OUTPUT_DIR}/test_win32_mcp_key_chord.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(STATUS "Added unit test: test_win32_mcp_key_chord")

# test_win32_mcp_input_plan --- deterministic coverage of the SendInput decision logic: absolute-
# coordinate mapping, virtual-screen bounds check (reject a click the OS would clamp to a desktop
# edge), mouse-button mapping, and the type_text keystroke plan (CRLF collapse, surrogate pairs).
# Windows-only (maps to Win32 MOUSEEVENTF_*/VK_* constants).
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_win32_mcp_input_plan.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_win32_mcp_input_plan.cpp")
endif()
    add_executable(test_win32_mcp_input_plan
        unit/test_win32_mcp_input_plan.cpp
    )
    set_target_properties(test_win32_mcp_input_plan PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_win32_mcp_input_plan PRIVATE
        sak_win32mcp
        Qt6::Core Qt6::Test ${PLATFORM_LIBS}
    )
    target_include_directories(test_win32_mcp_input_plan PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_win32_mcp_input_plan COMMAND test_win32_mcp_input_plan
             -o "${TEST_OUTPUT_DIR}/test_win32_mcp_input_plan.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(STATUS "Added unit test: test_win32_mcp_input_plan")

# test_win32_mcp_uia_ref --- deterministic coverage of the UIA ref-drift guard that protects
# uia_click_control / uia_get_control_value / dismiss_dialog from acting on a stale ref: identity is
# role + name + bounding-rect origin, and out-of-range against either walk fails closed. Pure logic.
add_executable(test_win32_mcp_uia_ref
    unit/test_win32_mcp_uia_ref.cpp
)
set_target_properties(test_win32_mcp_uia_ref PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_win32_mcp_uia_ref PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_win32_mcp_uia_ref PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_win32_mcp_uia_ref COMMAND test_win32_mcp_uia_ref
         -o "${TEST_OUTPUT_DIR}/test_win32_mcp_uia_ref.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_win32_mcp_uia_ref")

# test_win32_mcp_fingerprint --- deterministic coverage of the visual-fingerprint oracle behind
# compare_screenshots + wait_for_idle: grid sampling with a degenerate-buffer guard, the per-cell
# tolerance boundary, the changed-ratio boundary, and the signed->unsigned gray round-trip. Pure.
add_executable(test_win32_mcp_fingerprint
    unit/test_win32_mcp_fingerprint.cpp
)
set_target_properties(test_win32_mcp_fingerprint PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_win32_mcp_fingerprint PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_win32_mcp_fingerprint PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_win32_mcp_fingerprint COMMAND test_win32_mcp_fingerprint
         -o "${TEST_OUTPUT_DIR}/test_win32_mcp_fingerprint.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_win32_mcp_fingerprint")

# test_win32_mcp_json_clamp --- deterministic coverage of the wait-loop ms clamp: default fallback,
# floor/cap clamping, fractional truncation, and the regression where a huge JSON number must pin to
# the cap instead of overflowing the narrowing cast to the floor. Pure.
add_executable(test_win32_mcp_json_clamp
    unit/test_win32_mcp_json_clamp.cpp
)
set_target_properties(test_win32_mcp_json_clamp PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_win32_mcp_json_clamp PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_win32_mcp_json_clamp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_win32_mcp_json_clamp COMMAND test_win32_mcp_json_clamp
         -o "${TEST_OUTPUT_DIR}/test_win32_mcp_json_clamp.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_win32_mcp_json_clamp")

# test_win32_mcp_geometry --- deterministic coverage of the capture/OCR geometry math: downscale
# sizing (aspect + edge floor), capture-rect validation (empty / oversize guard), inverse-scale,
# and word-box mapping back to absolute screen pixels (a rounding/scale slip mislocates click_text).
add_executable(test_win32_mcp_geometry
    unit/test_win32_mcp_geometry.cpp
)
set_target_properties(test_win32_mcp_geometry PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_win32_mcp_geometry PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_win32_mcp_geometry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_win32_mcp_geometry COMMAND test_win32_mcp_geometry
         -o "${TEST_OUTPUT_DIR}/test_win32_mcp_geometry.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_win32_mcp_geometry")

# test_ai_credential_store - redactSecrets, the last line before a key reaches a log or a
# transcript. It had no test of its own until R5-LEDGER found two leaks in it.
add_executable(test_ai_credential_store
    unit/test_ai_credential_store.cpp
    support/junction_fixture.h
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_credential_store.cpp"
)
set_target_properties(test_ai_credential_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_credential_store PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_credential_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_credential_store PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_credential_store COMMAND test_ai_credential_store
         -o "${TEST_OUTPUT_DIR}/test_ai_credential_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_credential_store")

# test_ai_model_credential_store - the app folder's key vault, the only place a model credential is
# stored (plan 4.3, owner ruling D15): plain by default and readable with every user-bound API
# failing, optionally passphrase-protected (versioned header, 600,000 iterations, a wrong
# passphrase refused with no hint), both modes and the switch between them, the buffers wiped on
# lock, Reset, never written through a link (junction canary), session-only keys, a key bound to
# its origin, the one-time move of 0.9.3's DPAPI key file (moved, foreign and kept, retired by a new
# key, kept when the vault cannot take it), and nothing written outside the app folder: a child run
# of this program whose TEMP, TMP, LOCALAPPDATA, APPDATA and USERPROFILE are empty sandbox folders
# leaves them empty, nothing it writes to the real known folders holds its keys, and the Credential
# Manager and HKCU\Software gain nothing (read only). Compiles the store and CredentialStore with
# SAK_AI_TEST_HOOKS; reads the vendor rows from resources/ai.qrc.
add_executable(test_ai_model_credential_store
    unit/test_ai_model_credential_store.cpp
    support/junction_fixture.h
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_model_credential_store.cpp"
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_credential_store.cpp"
    ../resources/ai.qrc
)
set_target_properties(test_ai_model_credential_store PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_credential_store PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_credential_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_model_credential_store PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_model_credential_store COMMAND test_ai_model_credential_store
         -o "${TEST_OUTPUT_DIR}/test_ai_model_credential_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_model_credential_store PROPERTIES TIMEOUT 300)
message(STATUS "Added unit test: test_ai_model_credential_store")

add_executable(test_ai_command_guard
    unit/test_ai_command_guard.cpp
)
set_target_properties(test_ai_command_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_command_guard PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_command_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_command_guard COMMAND test_ai_command_guard
         -o "${TEST_OUTPUT_DIR}/test_ai_command_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_command_guard")

add_executable(test_ai_command_tool_planner
    unit/test_ai_command_tool_planner.cpp
)
set_target_properties(test_ai_command_tool_planner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_command_tool_planner PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_command_tool_planner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_command_tool_planner COMMAND test_ai_command_tool_planner
         -o "${TEST_OUTPUT_DIR}/test_ai_command_tool_planner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_command_tool_planner")

add_executable(test_ai_tool_call_router
    unit/test_ai_tool_call_router.cpp
    ../include/sak/ai/openai_response_types.h
)
set_target_properties(test_ai_tool_call_router PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_call_router PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_tool_call_router PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_call_router COMMAND test_ai_tool_call_router
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_call_router.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_call_router")

add_executable(test_ai_mcp_http_client
    unit/test_ai_mcp_http_client.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_mcp_http_client.cpp"
)
set_target_properties(test_ai_mcp_http_client PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_mcp_http_client PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Network Qt6::Test
)
target_include_directories(test_ai_mcp_http_client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_mcp_http_client PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_mcp_http_client COMMAND test_ai_mcp_http_client
         -o "${TEST_OUTPUT_DIR}/test_ai_mcp_http_client.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_mcp_http_client")

add_executable(test_ai_mcp_stdio_session
    unit/test_ai_mcp_stdio_session.cpp
    ${SAK_AI_MCP_STDIO_SESSION_TEST_HOOK_SOURCES}
    support/ai_mcp_native_fixture.h
)
set_target_properties(test_ai_mcp_stdio_session PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_mcp_stdio_session PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Test
)
target_include_directories(test_ai_mcp_stdio_session PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_mcp_stdio_session PRIVATE SAK_AI_TEST_HOOKS)
add_dependencies(test_ai_mcp_stdio_session sak_utility)
add_test(NAME test_ai_mcp_stdio_session COMMAND test_ai_mcp_stdio_session
         -o "${TEST_OUTPUT_DIR}/test_ai_mcp_stdio_session.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_mcp_stdio_session PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_mcp_stdio_session")

add_executable(test_ai_mcp_session_pool
    unit/test_ai_mcp_session_pool.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_mcp_session_pool.cpp"
    ${SAK_AI_MCP_STDIO_SESSION_TEST_HOOK_SOURCES}
    support/ai_mcp_native_fixture.h
    # The shipped provider catalog, for the gateway end-to-end row (MCPS-9).
    ../resources/ai.qrc
)
set_target_properties(test_ai_mcp_session_pool PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_mcp_session_pool PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Network Qt6::Test
)
target_include_directories(test_ai_mcp_session_pool PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_mcp_session_pool PRIVATE SAK_AI_TEST_HOOKS)
add_dependencies(test_ai_mcp_session_pool sak_utility)
add_test(NAME test_ai_mcp_session_pool COMMAND test_ai_mcp_session_pool
         -o "${TEST_OUTPUT_DIR}/test_ai_mcp_session_pool.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_mcp_session_pool PROPERTIES TIMEOUT 60)
message(STATUS "Added unit test: test_ai_mcp_session_pool")

add_executable(test_app_action_registry
    unit/test_app_action_registry.cpp
)
set_target_properties(test_app_action_registry PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_action_registry PRIVATE
    sak_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_app_action_registry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_action_registry COMMAND test_app_action_registry
         -o "${TEST_OUTPUT_DIR}/test_app_action_registry.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_app_action_registry")

add_executable(test_app_action_service
    unit/test_app_action_service.cpp
)
set_target_properties(test_app_action_service PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_action_service PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test advapi32 shell32
)
target_include_directories(test_app_action_service PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_action_service COMMAND test_app_action_service
         -o "${TEST_OUTPUT_DIR}/test_app_action_service.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_app_action_service")

add_executable(test_ai_conversation_store
    unit/test_ai_conversation_store.cpp
    ${SAK_AI_CONVERSATION_STORE_TEST_HOOK_SOURCES}
)
set_target_properties(test_ai_conversation_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_conversation_store PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_conversation_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_conversation_store PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_conversation_store COMMAND test_ai_conversation_store
         -o "${TEST_OUTPUT_DIR}/test_ai_conversation_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_conversation_store")

add_executable(test_ai_chat_title
    unit/test_ai_chat_title.cpp
)
set_target_properties(test_ai_chat_title PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_title PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_chat_title PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_chat_title COMMAND test_ai_chat_title
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_title.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_title")

# Compiles the broker with SAK_AI_TEST_HOOKS for its Job-factory seam: a launch whose
# kill-on-close Job cannot be created must be refused, never run uncontained.
add_executable(test_ai_execution_broker
    unit/test_ai_execution_broker.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_execution_broker.cpp"
)
set_target_properties(test_ai_execution_broker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_execution_broker PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_execution_broker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_execution_broker PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_execution_broker COMMAND test_ai_execution_broker
         -o "${TEST_OUTPUT_DIR}/test_ai_execution_broker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_execution_broker")

add_executable(test_ai_cancellation_token
    unit/test_ai_cancellation_token.cpp
)
set_target_properties(test_ai_cancellation_token PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_cancellation_token PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Concurrent Qt6::Test
)
target_include_directories(test_ai_cancellation_token PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_cancellation_token COMMAND test_ai_cancellation_token
         -o "${TEST_OUTPUT_DIR}/test_ai_cancellation_token.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_cancellation_token")

add_executable(test_ai_run_state
    unit/test_ai_run_state.cpp
)
set_target_properties(test_ai_run_state PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_run_state PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_run_state PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_run_state COMMAND test_ai_run_state
         -o "${TEST_OUTPUT_DIR}/test_ai_run_state.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_run_state")

add_executable(test_ai_human_gate_store
    unit/test_ai_human_gate_store.cpp
    support/junction_fixture.h
)
set_target_properties(test_ai_human_gate_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_human_gate_store PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_human_gate_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_human_gate_store COMMAND test_ai_human_gate_store
         -o "${TEST_OUTPUT_DIR}/test_ai_human_gate_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_human_gate_store")

add_executable(test_ai_recovery_policy
    unit/test_ai_recovery_policy.cpp
)
set_target_properties(test_ai_recovery_policy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_recovery_policy PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_recovery_policy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_recovery_policy COMMAND test_ai_recovery_policy
         -o "${TEST_OUTPUT_DIR}/test_ai_recovery_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_recovery_policy")

add_executable(test_ai_package_selection
    unit/test_ai_package_selection.cpp
)
set_target_properties(test_ai_package_selection PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_package_selection PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_package_selection PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_package_selection COMMAND test_ai_package_selection
         -o "${TEST_OUTPUT_DIR}/test_ai_package_selection.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_package_selection")

add_executable(test_ai_trace_store
    unit/test_ai_trace_store.cpp
    support/junction_fixture.h
)
set_target_properties(test_ai_trace_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_trace_store PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_trace_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_trace_store COMMAND test_ai_trace_store
         -o "${TEST_OUTPUT_DIR}/test_ai_trace_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_trace_store")

add_executable(test_ai_tool_policy
    unit/test_ai_tool_policy.cpp
)
set_target_properties(test_ai_tool_policy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_policy PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_tool_policy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_policy COMMAND test_ai_tool_policy
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_policy")

# test_ai_unattended_session - Unattended Full Access once per session (owner bug U1, 2026-11-19):
# one danger and one restore-point question per session, catastrophic and uninspectable steps and
# Win32 desktop-input tools refused with no prompt, Assisted asking per step as before, the
# session's boundaries, and the elevated helper held on a fake clock for the session only.
add_executable(test_ai_unattended_session
    unit/test_ai_unattended_session.cpp
)
set_target_properties(test_ai_unattended_session PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_unattended_session PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_unattended_session PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_unattended_session COMMAND test_ai_unattended_session
         -o "${TEST_OUTPUT_DIR}/test_ai_unattended_session.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_unattended_session PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_unattended_session")

add_executable(test_ai_skill_store
    unit/test_ai_skill_store.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_skill_store.cpp"
    ${CMAKE_SOURCE_DIR}/resources/ai.qrc
    fixtures/ai_store_crlf/ai_store_crlf.qrc
)
set_target_properties(test_ai_skill_store PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_skill_store PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_skill_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_skill_store PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_skill_store COMMAND test_ai_skill_store
         -o "${TEST_OUTPUT_DIR}/test_ai_skill_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_skill_store")

add_executable(test_ai_lease_manager
    unit/test_ai_lease_manager.cpp
)
set_target_properties(test_ai_lease_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_lease_manager PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_lease_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_lease_manager COMMAND test_ai_lease_manager
         -o "${TEST_OUTPUT_DIR}/test_ai_lease_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_lease_manager")

add_executable(test_ai_subagent_tool_executor
    unit/test_ai_subagent_tool_executor.cpp
)
set_target_properties(test_ai_subagent_tool_executor PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_subagent_tool_executor PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_subagent_tool_executor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_subagent_tool_executor COMMAND test_ai_subagent_tool_executor
         -o "${TEST_OUTPUT_DIR}/test_ai_subagent_tool_executor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_subagent_tool_executor")

add_executable(test_ai_tool_loop_detector
    unit/test_ai_tool_loop_detector.cpp
)
set_target_properties(test_ai_tool_loop_detector PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_loop_detector PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_tool_loop_detector PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_loop_detector COMMAND test_ai_tool_loop_detector
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_loop_detector.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_loop_detector")

# test_ai_agent_event --- the harness event union and its strict JSON codec
add_executable(test_ai_agent_event
    unit/test_ai_agent_event.cpp
)
set_target_properties(test_ai_agent_event PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_agent_event PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_agent_event PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_agent_event COMMAND test_ai_agent_event
         -o "${TEST_OUTPUT_DIR}/test_ai_agent_event.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_agent_event")

# test_ai_conversation --- the conversation reducer and its fail-closed invariants
add_executable(test_ai_conversation
    unit/test_ai_conversation.cpp
)
set_target_properties(test_ai_conversation PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_conversation PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_conversation PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_conversation COMMAND test_ai_conversation
         -o "${TEST_OUTPUT_DIR}/test_ai_conversation.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_conversation")

# test_ai_permission_engine --- the one pure permission judge across modes, tool classes and flags
add_executable(test_ai_permission_engine
    unit/test_ai_permission_engine.cpp
)
set_target_properties(test_ai_permission_engine PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_permission_engine PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_permission_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_permission_engine COMMAND test_ai_permission_engine
         -o "${TEST_OUTPUT_DIR}/test_ai_permission_engine.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_permission_engine")

# test_ai_approval_service --- the asynchronous approval service: re-judge, offered choices, settle once
add_executable(test_ai_approval_service
    unit/test_ai_approval_service.cpp
)
set_target_properties(test_ai_approval_service PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_approval_service PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_approval_service PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_approval_service COMMAND test_ai_approval_service
         -o "${TEST_OUTPUT_DIR}/test_ai_approval_service.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_approval_service")

# test_ai_turn_error --- a failed turn's errorKind from the model failure as data; only auth touches the key
add_executable(test_ai_turn_error
    unit/test_ai_turn_error.cpp
)
set_target_properties(test_ai_turn_error PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_turn_error PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_turn_error PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_turn_error COMMAND test_ai_turn_error
         -o "${TEST_OUTPUT_DIR}/test_ai_turn_error.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_turn_error")

# test_ai_steering_queue --- steering admitted in order, promoted never dropped, withdrawal, Stop, bounds
add_executable(test_ai_steering_queue
    unit/test_ai_steering_queue.cpp
)
set_target_properties(test_ai_steering_queue PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_steering_queue PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_steering_queue PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_steering_queue COMMAND test_ai_steering_queue
         -o "${TEST_OUTPUT_DIR}/test_ai_steering_queue.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_steering_queue")

# test_ai_repeat_guard --- the turn engine's repeat guard: canonical key, consecutive identical results
add_executable(test_ai_repeat_guard
    unit/test_ai_repeat_guard.cpp
)
set_target_properties(test_ai_repeat_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_repeat_guard PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_repeat_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_repeat_guard COMMAND test_ai_repeat_guard
         -o "${TEST_OUTPUT_DIR}/test_ai_repeat_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_repeat_guard")

# test_ai_system_prompt --- D-C18: the assembled system prompt is S.A.K.'s AI Assistant in every mode
add_executable(test_ai_system_prompt
    unit/test_ai_system_prompt.cpp
)
set_target_properties(test_ai_system_prompt PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_system_prompt PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_system_prompt PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_system_prompt COMMAND test_ai_system_prompt
         -o "${TEST_OUTPUT_DIR}/test_ai_system_prompt.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_system_prompt")

# test_ai_tool_scheduler --- one response's tool calls against H3's runner contract: overlap, order, Stop
add_executable(test_ai_tool_scheduler
    unit/test_ai_tool_scheduler.cpp
    support/ai_fake_tool_runner.h
)
set_target_properties(test_ai_tool_scheduler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_scheduler PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_tool_scheduler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_scheduler COMMAND test_ai_tool_scheduler
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_scheduler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_scheduler")

# test_ai_agent_session --- the turn engine through its session: one finalize, steering, Stop, errorKind
add_executable(test_ai_agent_session
    unit/test_ai_agent_session.cpp
    support/ai_turn_engine_fakes.h
)
set_target_properties(test_ai_agent_session PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_agent_session PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_agent_session PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_agent_session COMMAND test_ai_agent_session
         -o "${TEST_OUTPUT_DIR}/test_ai_agent_session.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_agent_session")

# test_ai_session_item_log --- H6: the item log; a restart restores the chat and its cursor, closes
# what was running, refuses a log the reducer refuses, never writes through a link; naming; an old
# chat opens read-only
add_executable(test_ai_session_item_log
    unit/test_ai_session_item_log.cpp
    support/ai_session_chat_rig.h
    support/ai_turn_engine_fakes.h
)
set_target_properties(test_ai_session_item_log PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_item_log PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_session_item_log PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_item_log COMMAND test_ai_session_item_log
         -o "${TEST_OUTPUT_DIR}/test_ai_session_item_log.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_session_item_log PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_session_item_log")

# test_ai_session_fork --- H6: fork and rewind make a new chat from the source's finished turns; the
# source is never changed (a rewind appends one note); stale cards and uncuttable histories refused
add_executable(test_ai_session_fork
    unit/test_ai_session_fork.cpp
    support/ai_session_chat_rig.h
    support/ai_turn_engine_fakes.h
)
set_target_properties(test_ai_session_fork PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_fork PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_session_fork PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_fork COMMAND test_ai_session_fork
         -o "${TEST_OUTPUT_DIR}/test_ai_session_fork.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_session_fork PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_session_fork")

# test_ai_chat_history_facts --- H6: each chat's manifest keeps forked_from and finished_turns for the
# history list (two additive keys 0.9.4 still reads); the backfill fills a chat written before them
# from its item log, off the GUI thread in bounded passes, never an open chat; 512 chats timed
add_executable(test_ai_chat_history_facts
    unit/test_ai_chat_history_facts.cpp
    support/ai_session_chat_rig.h
    support/ai_turn_engine_fakes.h
    support/junction_fixture.h
    ${SAK_AI_CONVERSATION_STORE_TEST_HOOK_SOURCES}
    ${SAK_AI_CHAT_HISTORY_FACTS_TEST_HOOK_SOURCES}
)
set_target_properties(test_ai_chat_history_facts PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_history_facts PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_chat_history_facts PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# The store's manifest-read hook counts the backfill's listings (one per run); the backfill's
# before-record hook slows a pass so the backfill can be destroyed in the middle of one.
target_compile_definitions(test_ai_chat_history_facts PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_chat_history_facts COMMAND test_ai_chat_history_facts
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_history_facts.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_chat_history_facts PROPERTIES TIMEOUT 300)
message(STATUS "Added unit test: test_ai_chat_history_facts")

# test_ai_session_resume_plan --- H6 D12: the resume plan places every unanswered call once (pre-round or
# settled, never both, never beside the cursor's outputs); opening a chat records the plan and runs nothing
add_executable(test_ai_session_resume_plan
    unit/test_ai_session_resume_plan.cpp
    support/ai_session_chat_rig.h
    support/ai_turn_engine_fakes.h
)
set_target_properties(test_ai_session_resume_plan PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_resume_plan PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_session_resume_plan PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_resume_plan COMMAND test_ai_session_resume_plan
         -o "${TEST_OUTPUT_DIR}/test_ai_session_resume_plan.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_session_resume_plan PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_session_resume_plan")

# test_ai_session_resume --- H6 D12 through the engine: a resumed approval is judged again under the mode
# of now (never replayed), the old id is dead, a call that ran is never run again, Stop ends a resume once
add_executable(test_ai_session_resume
    unit/test_ai_session_resume.cpp
    support/ai_turn_engine_fakes.h
)
set_target_properties(test_ai_session_resume PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_resume PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_session_resume PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_resume COMMAND test_ai_session_resume
         -o "${TEST_OUTPUT_DIR}/test_ai_session_resume.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_session_resume PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_session_resume")

# test_ai_chat_report --- H6 Report export: every item kind in its section, the three formats written into
# the chat's reports folder only, a planted secret redacted, the reports left out of the chat's files, a
# waiting approval noted, an empty chat refused, an old chat reported read-only, a junction refused
add_executable(test_ai_chat_report
    unit/test_ai_chat_report.cpp
    support/ai_session_chat_rig.h
    support/ai_turn_engine_fakes.h
    support/junction_fixture.h
)
set_target_properties(test_ai_chat_report PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_report PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test Crypt32
)
target_include_directories(test_ai_chat_report PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_chat_report COMMAND test_ai_chat_report
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_report.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_chat_report PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_chat_report")

# test_ai_model_client_failure --- ModelClient's failures as data and its retries, against a loopback vendor
add_executable(test_ai_model_client_failure
    unit/test_ai_model_client_failure.cpp
    support/loopback_http_server.h
    support/loopback_model_vendor.h
)
set_target_properties(test_ai_model_client_failure PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_client_failure PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_client_failure PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_client_failure COMMAND test_ai_model_client_failure
         -o "${TEST_OUTPUT_DIR}/test_ai_model_client_failure.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_model_client_failure")

# test_ai_question_rules --- what a question card may ask and which answers it accepts; the model texts
add_executable(test_ai_question_rules
    unit/test_ai_question_rules.cpp
)
set_target_properties(test_ai_question_rules PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_question_rules PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_question_rules PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_question_rules COMMAND test_ai_question_rules
         -o "${TEST_OUTPUT_DIR}/test_ai_question_rules.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_question_rules")

# test_ai_question_registry --- question cards settle exactly once; one decision per id; withdrawals; restore
add_executable(test_ai_question_registry
    unit/test_ai_question_registry.cpp
)
set_target_properties(test_ai_question_registry PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_question_registry PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_question_registry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_question_registry COMMAND test_ai_question_registry
         -o "${TEST_OUTPUT_DIR}/test_ai_question_registry.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_question_registry")

# test_ai_todo_state --- todo_write arguments, item rules, the list replaced wholesale
add_executable(test_ai_todo_state
    unit/test_ai_todo_state.cpp
)
set_target_properties(test_ai_todo_state PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_todo_state PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_todo_state PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_todo_state COMMAND test_ai_todo_state
         -o "${TEST_OUTPUT_DIR}/test_ai_todo_state.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_todo_state")

# test_ai_session_tool_runner --- ask_user and todo_write before H3's runner: every mode, Stop, pass-through
add_executable(test_ai_session_tool_runner
    unit/test_ai_session_tool_runner.cpp
)
set_target_properties(test_ai_session_tool_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_tool_runner PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_session_tool_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_tool_runner COMMAND test_ai_session_tool_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_session_tool_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_session_tool_runner")

# test_ai_session_questions --- question cards and todos through the whole product session
add_executable(test_ai_session_questions
    unit/test_ai_session_questions.cpp
)
set_target_properties(test_ai_session_questions PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_questions PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_session_questions PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_questions COMMAND test_ai_session_questions
         -o "${TEST_OUTPUT_DIR}/test_ai_session_questions.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_session_questions")

# test_ai_session_run_items --- workflow runs and sub-agents as chat items: folded once, refused, closed
add_executable(test_ai_session_run_items
    unit/test_ai_session_run_items.cpp
)
set_target_properties(test_ai_session_run_items PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_session_run_items PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_session_run_items PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_session_run_items COMMAND test_ai_session_run_items
         -o "${TEST_OUTPUT_DIR}/test_ai_session_run_items.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_session_run_items")

# test_ai_question_deferral --- question cards that never block: deferral, late answers, re-asks, cap, reminders
add_executable(test_ai_question_deferral
    unit/test_ai_question_deferral.cpp
)
set_target_properties(test_ai_question_deferral PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_question_deferral PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_question_deferral PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_question_deferral COMMAND test_ai_question_deferral
         -o "${TEST_OUTPUT_DIR}/test_ai_question_deferral.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_question_deferral")

# test_ai_header_odr_canary --- one TU with the AI headers together: a duplicate type fails to compile
add_executable(test_ai_header_odr_canary
    unit/test_ai_header_odr_canary.cpp
)
set_target_properties(test_ai_header_odr_canary PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_header_odr_canary PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_header_odr_canary PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_header_odr_canary COMMAND test_ai_header_odr_canary
         -o "${TEST_OUTPUT_DIR}/test_ai_header_odr_canary.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_header_odr_canary")

# test_ai_turn_request_composer --- the turn engine's request builder: route, instructions, chain or replayed history
add_executable(test_ai_turn_request_composer
    unit/test_ai_turn_request_composer.cpp
)
set_target_properties(test_ai_turn_request_composer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_turn_request_composer PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_turn_request_composer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_turn_request_composer COMMAND test_ai_turn_request_composer
         -o "${TEST_OUTPUT_DIR}/test_ai_turn_request_composer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_turn_request_composer")

# test_ai_chat_context --- one chat's attached files and instruction files: the allowed roots (a
# link out of them refused), the caps, each kind as a request part, a text file framed as untrusted
# data, instruction files as context notes, the old context.jsonl brought back, and no tool round or
# model reply reaching the store
add_executable(test_ai_chat_context
    unit/test_ai_chat_context.cpp
    support/ai_turn_engine_fakes.h
    support/junction_fixture.h
)
set_target_properties(test_ai_chat_context PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_context PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_chat_context PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_chat_context COMMAND test_ai_chat_context
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_context.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_context")

# test_ai_vault_gate --- the key vault opened natively before a turn's first request, never mid-turn
add_executable(test_ai_vault_gate
    unit/test_ai_vault_gate.cpp
)
set_target_properties(test_ai_vault_gate PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_vault_gate PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_vault_gate PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_vault_gate COMMAND test_ai_vault_gate
         -o "${TEST_OUTPUT_DIR}/test_ai_vault_gate.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_vault_gate")

# test_ai_chat_session_factory --- the product chat session end to end: ModelClient on loopback, the runner fake
add_executable(test_ai_chat_session_factory
    unit/test_ai_chat_session_factory.cpp
    support/ai_fake_tool_runner.h
    support/loopback_http_server.h
    support/loopback_model_vendor.h
)
set_target_properties(test_ai_chat_session_factory PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_session_factory PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_chat_session_factory PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_chat_session_factory COMMAND test_ai_chat_session_factory
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_session_factory.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_session_factory")

# test_ai_tool_runner --- the tool runner contract (every call settles exactly once) and the product runner
add_executable(test_ai_tool_runner
    unit/test_ai_tool_runner.cpp
)
set_target_properties(test_ai_tool_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_runner PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Concurrent Qt6::Test
)
target_include_directories(test_ai_tool_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_runner COMMAND test_ai_tool_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_runner")

# test_ai_tool_families --- download_file, sak_package_manager and sak_offline_downloader, headless
add_executable(test_ai_tool_families
    unit/test_ai_tool_families.cpp
)
set_target_properties(test_ai_tool_families PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_families PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test crypt32
)
target_include_directories(test_ai_tool_families PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_families COMMAND test_ai_tool_families
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_families.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_families")

# test_ai_command_tool_handler --- run_powershell, run_cmd and run_process, headless, through the tool runner
add_executable(test_ai_command_tool_handler
    unit/test_ai_command_tool_handler.cpp
)
set_target_properties(test_ai_command_tool_handler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_command_tool_handler PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_command_tool_handler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_command_tool_handler COMMAND test_ai_command_tool_handler
         -o "${TEST_OUTPUT_DIR}/test_ai_command_tool_handler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_command_tool_handler")

# test_ai_app_action_tool_handler --- sak_app_action as a headless tool family
add_executable(test_ai_app_action_tool_handler
    unit/test_ai_app_action_tool_handler.cpp
)
set_target_properties(test_ai_app_action_tool_handler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_app_action_tool_handler PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test crypt32
)
target_include_directories(test_ai_app_action_tool_handler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_app_action_tool_handler COMMAND test_ai_app_action_tool_handler
         -o "${TEST_OUTPUT_DIR}/test_ai_app_action_tool_handler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_app_action_tool_handler")

# test_ai_gateway_tool_handler --- sak_provider_gateway as a headless tool family (stand-in catalog, no server started)
add_executable(test_ai_gateway_tool_handler
    unit/test_ai_gateway_tool_handler.cpp
    ${SAK_AI_PROVIDER_REGISTRY_TEST_HOOK_SOURCES}
)
set_target_properties(test_ai_gateway_tool_handler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_gateway_tool_handler PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Concurrent Qt6::Network Qt6::Test crypt32
)
target_include_directories(test_ai_gateway_tool_handler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_gateway_tool_handler PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_gateway_tool_handler COMMAND test_ai_gateway_tool_handler
         -o "${TEST_OUTPUT_DIR}/test_ai_gateway_tool_handler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_gateway_tool_handler")

# test_ai_subagent_tool_handler --- delegate_subagent as a headless tool family
add_executable(test_ai_subagent_tool_handler
    unit/test_ai_subagent_tool_handler.cpp
    support/loopback_http_server.h
)
set_target_properties(test_ai_subagent_tool_handler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_subagent_tool_handler PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test crypt32 ${PLATFORM_LIBS}
)
target_include_directories(test_ai_subagent_tool_handler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_subagent_tool_handler COMMAND test_ai_subagent_tool_handler
         -o "${TEST_OUTPUT_DIR}/test_ai_subagent_tool_handler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_subagent_tool_handler")
# test_ai_flow_tool_handler --- run_workflow and flow_step over the Workflows chat runs
add_executable(test_ai_flow_tool_handler
    unit/test_ai_flow_tool_handler.cpp
)
set_target_properties(test_ai_flow_tool_handler PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_flow_tool_handler PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test
)
target_include_directories(test_ai_flow_tool_handler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_flow_tool_handler COMMAND test_ai_flow_tool_handler
         -o "${TEST_OUTPUT_DIR}/test_ai_flow_tool_handler.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_flow_tool_handler")

# test_ai_artifact_store --- where a tool call's files go: a run's own folder or its chat's
add_executable(test_ai_artifact_store
    unit/test_ai_artifact_store.cpp
)
set_target_properties(test_ai_artifact_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_artifact_store PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_artifact_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_artifact_store COMMAND test_ai_artifact_store
         -o "${TEST_OUTPUT_DIR}/test_ai_artifact_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_artifact_store")

# test_ai_read_tool_handlers --- sak_skill, sak_session_search and take_screenshot, headless
add_executable(test_ai_read_tool_handlers
    unit/test_ai_read_tool_handlers.cpp
)
set_target_properties(test_ai_read_tool_handlers PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_read_tool_handlers PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test crypt32
)
target_include_directories(test_ai_read_tool_handlers PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_read_tool_handlers COMMAND test_ai_read_tool_handlers
         -o "${TEST_OUTPUT_DIR}/test_ai_read_tool_handlers.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_read_tool_handlers")

# test_ai_app_action_family_ported_1..5 --- the AI panel's sak_app_action dispatch cases, on the
# headless family with no panel (tests/support/ai_app_action_family_fixture.h builds the service
# and registry the panel builds). They run the real app actions as the panel's suite did: a
# mutating case that runs changes only its own temp tree (one sends a temp file to the Recycle
# Bin, part 5 flushes the DNS resolver cache), and every other one is refused by its guard
# first. Like the panel's suite they link the bridge stub, which keeps the raw-filesystem driver
# out of the link (no case sets use_file_system_target). Part 1 also compiles the read-only
# actions with SAK_CORE_TEST_HOOKS for the leftover-scan, installed-program and drive
# stand-ins.
add_executable(test_ai_app_action_family_ported_1
    unit/test_ai_app_action_family_ported_1.cpp
    ${SAK_CORE_READONLY_ACTIONS_TEST_HOOK_SOURCES}
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
)
set_target_properties(test_ai_app_action_family_ported_1 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_compile_definitions(test_ai_app_action_family_ported_1 PRIVATE SAK_CORE_TEST_HOOKS)
target_link_libraries(test_ai_app_action_family_ported_1 PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network Qt6::Test
)
target_include_directories(test_ai_app_action_family_ported_1 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_app_action_family_ported_1 COMMAND test_ai_app_action_family_ported_1
         -o "${TEST_OUTPUT_DIR}/test_ai_app_action_family_ported_1.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_app_action_family_ported_1")

add_executable(test_ai_app_action_family_ported_2
    unit/test_ai_app_action_family_ported_2.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
)
set_target_properties(test_ai_app_action_family_ported_2 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_app_action_family_ported_2 PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network Qt6::Test
)
target_include_directories(test_ai_app_action_family_ported_2 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_app_action_family_ported_2 COMMAND test_ai_app_action_family_ported_2
         -o "${TEST_OUTPUT_DIR}/test_ai_app_action_family_ported_2.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_app_action_family_ported_2")

add_executable(test_ai_app_action_family_ported_3
    unit/test_ai_app_action_family_ported_3.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
)
set_target_properties(test_ai_app_action_family_ported_3 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_app_action_family_ported_3 PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network Qt6::Test
)
target_include_directories(test_ai_app_action_family_ported_3 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_app_action_family_ported_3 COMMAND test_ai_app_action_family_ported_3
         -o "${TEST_OUTPUT_DIR}/test_ai_app_action_family_ported_3.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_app_action_family_ported_3")

add_executable(test_ai_app_action_family_ported_4
    unit/test_ai_app_action_family_ported_4.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
)
set_target_properties(test_ai_app_action_family_ported_4 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_app_action_family_ported_4 PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network Qt6::Test
)
target_include_directories(test_ai_app_action_family_ported_4 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_app_action_family_ported_4 COMMAND test_ai_app_action_family_ported_4
         -o "${TEST_OUTPUT_DIR}/test_ai_app_action_family_ported_4.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_app_action_family_ported_4")

add_executable(test_ai_app_action_family_ported_5
    unit/test_ai_app_action_family_ported_5.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
)
set_target_properties(test_ai_app_action_family_ported_5 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_app_action_family_ported_5 PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network Qt6::Test
)
target_include_directories(test_ai_app_action_family_ported_5 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_app_action_family_ported_5 COMMAND test_ai_app_action_family_ported_5
         -o "${TEST_OUTPUT_DIR}/test_ai_app_action_family_ported_5.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_app_action_family_ported_5")

# test_ai_tool_families_ported --- the AI panel's sak_package_manager, sak_offline_downloader and
# sak_skill dispatch cases, on the headless families with no panel
add_executable(test_ai_tool_families_ported
    unit/test_ai_tool_families_ported.cpp
)
set_target_properties(test_ai_tool_families_ported PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_families_ported PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test
)
target_include_directories(test_ai_tool_families_ported PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_families_ported COMMAND test_ai_tool_families_ported
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_families_ported.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_families_ported")

# test_ai_elevation_holds --- the AI and flow side's elevated helper, shared by reference count
add_executable(test_ai_elevation_holds
    unit/test_ai_elevation_holds.cpp
)
set_target_properties(test_ai_elevation_holds PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_elevation_holds PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_elevation_holds PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_elevation_holds COMMAND test_ai_elevation_holds
         -o "${TEST_OUTPUT_DIR}/test_ai_elevation_holds.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_elevation_holds")

# test_ai_web_fetch_tool --- web_fetch: the public-address rule, DNS pinning, redirects, caps, Stop
add_executable(test_ai_web_fetch_tool
    unit/test_ai_web_fetch_tool.cpp
)
set_target_properties(test_ai_web_fetch_tool PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_web_fetch_tool PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_web_fetch_tool PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_web_fetch_tool COMMAND test_ai_web_fetch_tool
         -o "${TEST_OUTPUT_DIR}/test_ai_web_fetch_tool.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_web_fetch_tool")

# test_ai_restore_point_service --- the AI session's restore point, created off the GUI thread (D2)
add_executable(test_ai_restore_point_service
    unit/test_ai_restore_point_service.cpp
)
set_target_properties(test_ai_restore_point_service PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_restore_point_service PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test
)
target_include_directories(test_ai_restore_point_service PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_restore_point_service COMMAND test_ai_restore_point_service
         -o "${TEST_OUTPUT_DIR}/test_ai_restore_point_service.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_restore_point_service")

# test_ai_product_tool_runner --- the product tool runner built from app-owned services
add_executable(test_ai_product_tool_runner
    unit/test_ai_product_tool_runner.cpp
)
set_target_properties(test_ai_product_tool_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_product_tool_runner PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::Test crypt32
)
target_include_directories(test_ai_product_tool_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_product_tool_runner COMMAND test_ai_product_tool_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_product_tool_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_product_tool_runner")

# test_ai_compaction_policy --- H7: the automatic-compaction economics (debt, cooldown, floors, transitions) and the latch
add_executable(test_ai_compaction_policy
    unit/test_ai_compaction_policy.cpp
)
set_target_properties(test_ai_compaction_policy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_compaction_policy PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_compaction_policy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_compaction_policy COMMAND test_ai_compaction_policy
         -o "${TEST_OUTPUT_DIR}/test_ai_compaction_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_compaction_policy")

# test_ai_compaction_history --- H7: the compaction record, the compacted replay, the tail, the fork rule, the summary plan
add_executable(test_ai_compaction_history
    unit/test_ai_compaction_history.cpp
)
set_target_properties(test_ai_compaction_history PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_compaction_history PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_compaction_history PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_compaction_history COMMAND test_ai_compaction_history
         -o "${TEST_OUTPUT_DIR}/test_ai_compaction_history.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_compaction_history")

# test_ai_observation_pack --- H7: packing a long tool output after two whole sends, and recall_output paging it back
add_executable(test_ai_observation_pack
    unit/test_ai_observation_pack.cpp
)
set_target_properties(test_ai_observation_pack PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_observation_pack PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_observation_pack PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_observation_pack COMMAND test_ai_observation_pack
         -o "${TEST_OUTPUT_DIR}/test_ai_observation_pack.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_observation_pack")

# test_ai_context_meter --- H7: the contextUsage levels, the window rule and the request token estimate
add_executable(test_ai_context_meter
    unit/test_ai_context_meter.cpp
)
set_target_properties(test_ai_context_meter PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_context_meter PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_context_meter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_context_meter COMMAND test_ai_context_meter
         -o "${TEST_OUTPUT_DIR}/test_ai_context_meter.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_context_meter")

# test_ai_compaction --- H7: the context stage wired into the turn engine: manual and automatic compaction, Stop, the queue, overflow
add_executable(test_ai_compaction
    unit/test_ai_compaction.cpp
    support/ai_turn_engine_fakes.h
    support/loopback_model_vendor.h
)
set_target_properties(test_ai_compaction PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_compaction PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_compaction PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_compaction COMMAND test_ai_compaction
         -o "${TEST_OUTPUT_DIR}/test_ai_compaction.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_compaction")

# test_ai_model_client_capability --- H7: ModelClient::capabilityFor, the row with the price book facts (an Ollama user window)
add_executable(test_ai_model_client_capability
    unit/test_ai_model_client_capability.cpp
    support/loopback_model_vendor.h
)
set_target_properties(test_ai_model_client_capability PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_model_client_capability PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_model_client_capability PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_model_client_capability COMMAND test_ai_model_client_capability
         -o "${TEST_OUTPUT_DIR}/test_ai_model_client_capability.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_model_client_capability")

# test_ai_compaction_eval --- H7/F1: the paired auto-compaction evaluation's dry runs (task set, runner, floors, criteria)
add_executable(test_ai_compaction_eval
    unit/test_ai_compaction_eval.cpp
    support/ai_compaction_eval.cpp
    support/ai_compaction_eval.h
    support/ai_compaction_eval_fake_model.h
    support/ai_compaction_eval_run.cpp
    support/ai_compaction_eval_run.h
    support/ai_compaction_eval_tasks.cpp
    support/ai_compaction_eval_tasks.h
    support/loopback_model_vendor.h
)
set_target_properties(test_ai_compaction_eval PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_compaction_eval PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_compaction_eval PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_compaction_eval COMMAND test_ai_compaction_eval
         -o "${TEST_OUTPUT_DIR}/test_ai_compaction_eval.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_compaction_eval")

# test_ai_protocol_schema --- the H1 codec against the vendored chat protocol JSON Schema
add_executable(test_ai_protocol_schema
    unit/test_ai_protocol_schema.cpp
    support/ai_protocol_schema_check.cpp
    support/ai_protocol_schema_check.h
)
set_target_properties(test_ai_protocol_schema PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_compile_definitions(test_ai_protocol_schema PRIVATE
    SAK_AI_PROTOCOL_SCHEMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ai_protocol_schema"
)
target_link_libraries(test_ai_protocol_schema PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_protocol_schema PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_protocol_schema COMMAND test_ai_protocol_schema
         -o "${TEST_OUTPUT_DIR}/test_ai_protocol_schema.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_protocol_schema")

# The chat view (UI1). The protocol suites check against the schemas the bundle ships
# (resources/web/chat/schemas), and test_ai_webview_protocol compiles the bundle in as the program does.
set(_sak_ai_chat_test_links
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS})

# test_ai_webview_protocol --- the chat wire both ways, the bridge, the theme map and the vendored bundle
add_executable(test_ai_webview_protocol
    unit/test_ai_webview_protocol.cpp
    support/ai_protocol_schema_check.cpp
    support/ai_protocol_schema_check.h
    ../resources/web_chat.qrc
    ../resources/ai_chat_mark.qrc
)
set_target_properties(test_ai_webview_protocol PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_webview_protocol PRIVATE ${_sak_ai_chat_test_links})
target_include_directories(test_ai_webview_protocol PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(test_ai_webview_protocol PRIVATE
    SAK_AI_PROTOCOL_SCHEMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../resources/web/chat/schemas"
)
add_test(NAME test_ai_webview_protocol COMMAND test_ai_webview_protocol
         -o "${TEST_OUTPUT_DIR}/test_ai_webview_protocol.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_webview_protocol")

# test_ai_chat_controller --- the chat controller against a scripted fake session
add_executable(test_ai_chat_controller
    unit/test_ai_chat_controller.cpp
    support/ai_protocol_schema_check.cpp
    support/ai_protocol_schema_check.h
    ../resources/ai_chat_mark.qrc
)
set_target_properties(test_ai_chat_controller PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_controller PRIVATE ${_sak_ai_chat_test_links})
target_include_directories(test_ai_chat_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(test_ai_chat_controller PRIVATE
    SAK_AI_PROTOCOL_SCHEMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../resources/web/chat/schemas"
    SAK_APP_ICON_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../resources/icon.ico"
)
add_test(NAME test_ai_chat_controller COMMAND test_ai_chat_controller
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_controller")

# test_ai_chat_compact --- H7's compaction on the mounted chat: the page's compact and /report through
# the controller to the product session on a loopback vendor, each refusal said on the page
add_executable(test_ai_chat_compact
    unit/test_ai_chat_compact.cpp
    support/ai_chat_waiting_card.h
    support/ai_fake_tool_runner.h
    support/ai_protocol_schema_check.cpp
    support/ai_protocol_schema_check.h
    support/loopback_http_server.h
    support/loopback_model_vendor.h
    ../resources/ai_chat_mark.qrc
)
set_target_properties(test_ai_chat_compact PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_compact PRIVATE ${_sak_ai_chat_test_links} Qt6::Network)
target_include_directories(test_ai_chat_compact PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(test_ai_chat_compact PRIVATE
    SAK_AI_PROTOCOL_SCHEMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../resources/web/chat/schemas"
)
add_test(NAME test_ai_chat_compact COMMAND test_ai_chat_compact
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_compact.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_compact")

# test_ai_vault_unlock_dialog --- the native key-vault unlock dialog, offscreen
add_executable(test_ai_vault_unlock_dialog
    unit/test_ai_vault_unlock_dialog.cpp
)
set_target_properties(test_ai_vault_unlock_dialog PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_vault_unlock_dialog PRIVATE ${_sak_ai_chat_test_links})
target_include_directories(test_ai_vault_unlock_dialog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_vault_unlock_dialog COMMAND test_ai_vault_unlock_dialog
         -o "${TEST_OUTPUT_DIR}/test_ai_vault_unlock_dialog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_vault_unlock_dialog")

# test_ai_chat_report_command --- H6 Report export, offscreen: /report names a format and never a place,
# the page cannot open the Save a copy dialog nor name its path, and a copy goes only where the user picked
add_executable(test_ai_chat_report_command
    unit/test_ai_chat_report_command.cpp
)
set_target_properties(test_ai_chat_report_command PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_report_command PRIVATE ${_sak_ai_chat_test_links})
target_include_directories(test_ai_chat_report_command PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_chat_report_command COMMAND test_ai_chat_report_command
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_report_command.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_ai_chat_report_command PROPERTIES TIMEOUT 120)
message(STATUS "Added unit test: test_ai_chat_report_command")

# test_ai_chat_web_view --- deferred creation of the chat view, the native confirm presenter, the GPU setting,
# the chat settings dialog
add_executable(test_ai_chat_web_view
    unit/test_ai_chat_web_view.cpp
    support/ai_fake_chat_web_view.h
    ../resources/ai_chat_mark.qrc
)
set_target_properties(test_ai_chat_web_view PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_chat_web_view PRIVATE ${_sak_ai_chat_test_links})
target_include_directories(test_ai_chat_web_view PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
add_test(NAME test_ai_chat_web_view COMMAND test_ai_chat_web_view
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_web_view.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_web_view")

# test_ai_chat_session_host --- what the chat runs on with the web host: the one tool runner, the
# workflow catalog in the prompt, the dialogs the chat opens, the deferred Chat page
add_executable(test_ai_chat_session_host
    unit/test_ai_chat_session_host.cpp
    support/ai_chat_waiting_card.h
    support/ai_fake_chat_web_view.h
    support/ai_fake_tool_runner.h
    support/ai_protocol_schema_check.cpp
    support/ai_protocol_schema_check.h
    support/ai_turn_engine_fakes.h
    support/loopback_http_server.h
    support/loopback_model_vendor.h
    ${SAK_AI_CHAT_HISTORY_FACTS_TEST_HOOK_SOURCES}
)
# The model vendor catalog every case reads through ModelVendorRegistry::builtin()
# (resources/ai.qrc): the program's own resources.
sak_add_product_resources(test_ai_chat_session_host)
set_target_properties(test_ai_chat_session_host PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
# Qt6::Network: the scripted loopback vendor the cases' real turns run against.
target_link_libraries(test_ai_chat_session_host PRIVATE ${_sak_ai_chat_test_links} Qt6::Network)
target_include_directories(test_ai_chat_session_host PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
# What reaches the page through the real session is checked against the schemas the bundle
# ships. (The panel-mount case moved to test_ai_panel_web_mount, built only with the web host.)
target_compile_definitions(test_ai_chat_session_host PRIVATE
    SAK_AI_PROTOCOL_SCHEMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../resources/web/chat/schemas")
# The history backfill's before-record hook holds a pass while the host is destroyed.
target_compile_definitions(test_ai_chat_session_host PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_chat_session_host COMMAND test_ai_chat_session_host
         -o "${TEST_OUTPUT_DIR}/test_ai_chat_session_host.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_chat_session_host")

add_executable(test_ai_package_tool_planner
    unit/test_ai_package_tool_planner.cpp
)
set_target_properties(test_ai_package_tool_planner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_package_tool_planner PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_package_tool_planner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_package_tool_planner COMMAND test_ai_package_tool_planner
         -o "${TEST_OUTPUT_DIR}/test_ai_package_tool_planner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_package_tool_planner")

add_executable(test_ai_offline_downloader_tool_runner
    unit/test_ai_offline_downloader_tool_runner.cpp
)
set_target_properties(test_ai_offline_downloader_tool_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_offline_downloader_tool_runner PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_offline_downloader_tool_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_offline_downloader_tool_runner
         COMMAND test_ai_offline_downloader_tool_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_offline_downloader_tool_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_offline_downloader_tool_runner")

add_executable(test_ai_workflow_powershell_tool_runner
    unit/test_ai_workflow_powershell_tool_runner.cpp
)
set_target_properties(test_ai_workflow_powershell_tool_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_workflow_powershell_tool_runner PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ai_workflow_powershell_tool_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_workflow_powershell_tool_runner
         COMMAND test_ai_workflow_powershell_tool_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_workflow_powershell_tool_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_workflow_powershell_tool_runner")

add_executable(test_ai_tool_dispatcher
    unit/test_ai_tool_dispatcher.cpp
)
set_target_properties(test_ai_tool_dispatcher PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_dispatcher PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_tool_dispatcher PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_dispatcher COMMAND test_ai_tool_dispatcher
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_dispatcher.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_dispatcher")

add_executable(test_ai_tool_turn
    unit/test_ai_tool_turn.cpp
    ../include/sak/ai/openai_response_types.h
)
set_target_properties(test_ai_tool_turn PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_turn PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_tool_turn PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_turn COMMAND test_ai_tool_turn
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_turn.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_turn")

add_executable(test_ai_tool_result_recorder
    unit/test_ai_tool_result_recorder.cpp
)
set_target_properties(test_ai_tool_result_recorder PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_tool_result_recorder PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test crypt32
)
target_include_directories(test_ai_tool_result_recorder PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_tool_result_recorder COMMAND test_ai_tool_result_recorder
         -o "${TEST_OUTPUT_DIR}/test_ai_tool_result_recorder.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_tool_result_recorder")

add_executable(test_ai_run_state_store
    unit/test_ai_run_state_store.cpp
    support/junction_fixture.h
)
set_target_properties(test_ai_run_state_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_run_state_store PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_run_state_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_run_state_store COMMAND test_ai_run_state_store
         -o "${TEST_OUTPUT_DIR}/test_ai_run_state_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_run_state_store")

add_executable(test_ai_subagent_runner
    unit/test_ai_subagent_runner.cpp
)
set_target_properties(test_ai_subagent_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_subagent_runner PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_subagent_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_subagent_runner COMMAND test_ai_subagent_runner
         -o "${TEST_OUTPUT_DIR}/test_ai_subagent_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_subagent_runner")

add_executable(test_ai_orchestrator
    unit/test_ai_orchestrator.cpp
)

add_executable(test_ai_workflow_evals
    unit/test_ai_workflow_evals.cpp
)
set_target_properties(test_ai_workflow_evals PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_workflow_evals PRIVATE sak_ai_core Qt6::Core Qt6::Test)
target_include_directories(test_ai_workflow_evals PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_workflow_evals COMMAND test_ai_workflow_evals
         -o "${TEST_OUTPUT_DIR}/test_ai_workflow_evals.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_workflow_evals")
set_target_properties(test_ai_orchestrator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_orchestrator PRIVATE
    sak_ai_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_orchestrator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ai_orchestrator COMMAND test_ai_orchestrator
         -o "${TEST_OUTPUT_DIR}/test_ai_orchestrator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_orchestrator")

add_executable(test_ai_workflow_store
    unit/test_ai_workflow_store.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_workflow_store.cpp"
    ../resources/ai.qrc
    fixtures/ai_store_crlf/ai_store_crlf.qrc
)
set_target_properties(test_ai_workflow_store PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ai_workflow_store PRIVATE
    sak_ai_core sak_foundation
    Qt6::Core Qt6::Test
)
target_include_directories(test_ai_workflow_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_ai_workflow_store PRIVATE SAK_AI_TEST_HOOKS)
add_test(NAME test_ai_workflow_store COMMAND test_ai_workflow_store
         -o "${TEST_OUTPUT_DIR}/test_ai_workflow_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ai_workflow_store")

# Workflows (sak_flow): the strict JSON, schema, store, history, linter and catalog.

add_executable(test_flow_json
    unit/test_flow_json.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_json PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_json PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_json PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_json COMMAND test_flow_json
         -o "${TEST_OUTPUT_DIR}/test_flow_json.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_json")

add_executable(test_flow_schema
    unit/test_flow_schema.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_schema PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_schema PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_schema PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_schema COMMAND test_flow_schema
         -o "${TEST_OUTPUT_DIR}/test_flow_schema.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_schema")

add_executable(test_flow_store
    unit/test_flow_store.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_store PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_store PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_store PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_store COMMAND test_flow_store
         -o "${TEST_OUTPUT_DIR}/test_flow_store.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_store")

add_executable(test_flow_history
    unit/test_flow_history.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_history PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_history PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_history PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_history COMMAND test_flow_history
         -o "${TEST_OUTPUT_DIR}/test_flow_history.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_history")

add_executable(test_flow_lint
    unit/test_flow_lint.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_lint PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_lint PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_lint PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_lint COMMAND test_flow_lint
         -o "${TEST_OUTPUT_DIR}/test_flow_lint.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_lint")

add_executable(test_flow_catalog
    unit/test_flow_catalog.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_catalog PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_catalog PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_catalog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_catalog COMMAND test_flow_catalog
         -o "${TEST_OUTPUT_DIR}/test_flow_catalog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_catalog")

# The old-format reader (what it reads and what it refuses, as the old loader did) and the
# converter: the old built-in workflows are read from the program's own resources and each
# conversion is compared with its reviewed golden copy under fixtures/flows/converted.
add_executable(test_flow_converter
    unit/test_flow_converter.cpp
    ../resources/ai.qrc
)
set_target_properties(test_flow_converter PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_converter PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_converter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_flow_converter PRIVATE
    SAK_FLOW_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flows"
)
add_test(NAME test_flow_converter COMMAND test_flow_converter
         -o "${TEST_OUTPUT_DIR}/test_flow_converter.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_converter")

add_executable(test_flow_runner
    unit/test_flow_runner.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_runner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_runner PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_runner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_runner COMMAND test_flow_runner
         -o "${TEST_OUTPUT_DIR}/test_flow_runner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_runner")

# test_flow_harness_host - a standalone workflow run over the AI harness's path, with fakes only
# (the tool runner is the contract's scripted fake, support/ai_fake_tool_runner.h): the engine's
# verdicts on the runner's prepare() in both modes, Assisted's cards, the native-only high-stakes
# step, Unattended's up-front questions and catastrophic refusal, no runner, the disk pin, run()
# and its refusal, each settlement kind as the step's result, a second settlement dropped, the
# settlement observer's change log (this run's mutating calls only) and Stop. No real disk; every
# file in a temporary folder.
add_executable(test_flow_harness_host
    unit/test_flow_harness_host.cpp
    unit/flow_test_support.h
    support/ai_fake_tool_runner.h
)
set_target_properties(test_flow_harness_host PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_harness_host PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_harness_host PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_harness_host COMMAND test_flow_harness_host
         -o "${TEST_OUTPUT_DIR}/test_flow_harness_host.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_harness_host")

# test_flow_chat_runs - a workflow run started in the chat (FlowChatRuns), with fakes only (the
# contract's scripted tool runner, a real approval service standing in for the program's, a sink
# that records what reaches the chat): the catalog, exactly one finish per accepted call and none
# for a refused one, one call per run, the open step and flow_step's refusals, inputs asked of the
# person, only withdrawals as questionSettled, the item's life, approvals on the program's
# service, cancelChat, callAbandoned, the always-run steps after an abandon (judged, never asked,
# recorded) and the package intent. Every file in a temporary folder.
add_executable(test_flow_chat_runs
    unit/test_flow_chat_runs.cpp
    unit/flow_test_support.h
    support/ai_fake_tool_runner.h
)
set_target_properties(test_flow_chat_runs PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_chat_runs PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_chat_runs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_chat_runs COMMAND test_flow_chat_runs
         -o "${TEST_OUTPUT_DIR}/test_flow_chat_runs.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_chat_runs")

add_executable(test_flow_qc
    unit/test_flow_qc.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_qc PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_qc PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_qc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_qc COMMAND test_flow_qc
         -o "${TEST_OUTPUT_DIR}/test_flow_qc.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_qc")

add_executable(test_flow_change_log
    unit/test_flow_change_log.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_change_log PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_change_log PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_change_log PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_change_log COMMAND test_flow_change_log
         -o "${TEST_OUTPUT_DIR}/test_flow_change_log.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_change_log")

add_executable(test_flow_report
    unit/test_flow_report.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_report PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_report PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_report PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_report COMMAND test_flow_report
         -o "${TEST_OUTPUT_DIR}/test_flow_report.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_report")

add_executable(test_flow_bundle
    unit/test_flow_bundle.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_bundle PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_bundle PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_bundle PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_bundle COMMAND test_flow_bundle
         -o "${TEST_OUTPUT_DIR}/test_flow_bundle.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_bundle")

# Every built-in workflow against S.A.K.'s real action registry (registration only; nothing runs),
# and no built-in shell step read as obfuscated unless recorded
# (fixtures/flows/builtin_manifest_exemption_steps.json).
add_executable(test_flow_builtins
    unit/test_flow_builtins.cpp
)
set_target_properties(test_flow_builtins PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_builtins PRIVATE sak_flow sak_core Qt6::Core Qt6::Test)
target_include_directories(test_flow_builtins PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_flow_builtins PRIVATE
    SAK_FLOW_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flows"
)
add_test(NAME test_flow_builtins COMMAND test_flow_builtins
         -o "${TEST_OUTPUT_DIR}/test_flow_builtins.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_builtins")

# The built-in manifest (resources/flows/builtin-manifest.json) against the built-ins compiled in:
# every document and command step pinned, the generator's hashing rules, every difference found.
add_executable(test_flow_builtin_manifest
    unit/test_flow_builtin_manifest.cpp
)
set_target_properties(test_flow_builtin_manifest PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_builtin_manifest PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_builtin_manifest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_builtin_manifest COMMAND test_flow_builtin_manifest
         -o "${TEST_OUTPUT_DIR}/test_flow_builtin_manifest.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_builtin_manifest")

# The converted old built-ins against their reviewed goldens (fixtures/flows/converted, which stand
# in for the old orchestrator) on the workflow runner over the same fakes, and the shipped copies
# against the goldens except the recorded rewrites (fixtures/flows/rewritten_commands.json).
add_executable(test_flow_equivalence
    unit/test_flow_equivalence.cpp
    ../resources/ai.qrc
)
set_target_properties(test_flow_equivalence PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_equivalence PRIVATE sak_flow Qt6::Core Qt6::Test)
target_include_directories(test_flow_equivalence PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_flow_equivalence PRIVATE
    SAK_FLOW_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/flows"
)
add_test(NAME test_flow_equivalence COMMAND test_flow_equivalence
         -o "${TEST_OUTPUT_DIR}/test_flow_equivalence.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_equivalence")

# The Workflows tab's headless library: list, outline, new, duplicate, delete, import, export.
add_executable(test_flow_library
    unit/test_flow_library.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_library PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_library PRIVATE sak_flow sak_core Qt6::Core Qt6::Test)
target_include_directories(test_flow_library PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_library COMMAND test_flow_library
         -o "${TEST_OUTPUT_DIR}/test_flow_library.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_library")

# test_flow_placeholders - a step's ${key} placeholders: a value filled into a PowerShell
# single-quoted literal has its quotes doubled, and a shell command template is accepted only when
# every placeholder is provably inert. Pure functions; no files.
add_executable(test_flow_placeholders
    unit/test_flow_placeholders.cpp
)
set_target_properties(test_flow_placeholders PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_placeholders PRIVATE sak_flow_placeholders Qt6::Core Qt6::Test)
target_include_directories(test_flow_placeholders PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_placeholders COMMAND test_flow_placeholders
         -o "${TEST_OUTPUT_DIR}/test_flow_placeholders.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_placeholders")

# test_flow_legacy_migration - the technician's own workflows from the old format, converted into
# the store when the Workflows library first opens: saved with a change note and moved to
# data/flows/legacy, a failure listed in conversion-report.json and kept, nothing converted twice,
# an old built-in's id not converted again, nothing written outside the data folder (a junction
# canary), and nothing created when there is nothing to convert. Temporary folders throughout.
add_executable(test_flow_legacy_migration
    unit/test_flow_legacy_migration.cpp
    unit/flow_test_support.h
    support/junction_fixture.h
)
set_target_properties(test_flow_legacy_migration PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_legacy_migration PRIVATE sak_flow sak_core Qt6::Core Qt6::Test)
target_include_directories(test_flow_legacy_migration PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_legacy_migration COMMAND test_flow_legacy_migration
         -o "${TEST_OUTPUT_DIR}/test_flow_legacy_migration.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_legacy_migration")

# test_flows_panel - the Workflows tab on screen and its import review
add_executable(test_flows_panel
    unit/test_flows_panel.cpp
    unit/flow_test_support.h
    support/ai_fake_tool_runner.h
)
set_target_properties(test_flows_panel PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flows_panel PRIVATE
    sak_gui sak_flow sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_flows_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flows_panel COMMAND test_flows_panel
         -o "${TEST_OUTPUT_DIR}/test_flows_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform.
set_tests_properties(test_flows_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_flows_panel")

# test_flow_bridge - the Workflows canvas's bridge without a page: every message checked, every
# reply's shape, the native-dialog hooks, the base revision and the built-in guard.
add_executable(test_flow_bridge
    unit/test_flow_bridge.cpp
    unit/flow_test_support.h
)
set_target_properties(test_flow_bridge PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flow_bridge PRIVATE
    sak_gui sak_flow sak_web_host_policy sak_ai_core sak_win32mcp sak_core sak_partition_fs
    sak_foundation Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_flow_bridge PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flow_bridge COMMAND test_flow_bridge
         -o "${TEST_OUTPUT_DIR}/test_flow_bridge.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flow_bridge")

# test_flows_canvas_bundle - the canvas page as compiled in (resources/web_flows.qrc), read
# without a browser: no HTML sink, eval, inline script or style; the entry's CSP; the
# interceptor's file types; ASCII; and the files are exactly manifest.json's, by SHA-256.
add_executable(test_flows_canvas_bundle
    unit/test_flows_canvas_bundle.cpp
    ../resources/web_flows.qrc
)
set_target_properties(test_flows_canvas_bundle PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flows_canvas_bundle PRIVATE
    sak_web_host_policy Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
# The manifest and the page's source folder are read from the source tree.
target_compile_definitions(test_flows_canvas_bundle PRIVATE SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME test_flows_canvas_bundle COMMAND test_flows_canvas_bundle
         -o "${TEST_OUTPUT_DIR}/test_flows_canvas_bundle.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flows_canvas_bundle")

add_executable(test_smart_disk_analyzer
    unit/test_smart_disk_analyzer.cpp
)
set_target_properties(test_smart_disk_analyzer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_smart_disk_analyzer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_smart_disk_analyzer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_smart_disk_analyzer COMMAND test_smart_disk_analyzer
         -o "${TEST_OUTPUT_DIR}/test_smart_disk_analyzer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_smart_disk_analyzer")

# test_user_profile_app_restore_flow - a scanned app reaches the restore page as an install offer
add_executable(test_user_profile_app_restore_flow
    unit/test_user_profile_app_restore_flow.cpp
    support/junction_fixture.h
    ../resources/icons.qrc
)
set_target_properties(test_user_profile_app_restore_flow PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_profile_app_restore_flow PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_user_profile_app_restore_flow PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_profile_app_restore_flow COMMAND test_user_profile_app_restore_flow
         -o "${TEST_OUTPUT_DIR}/test_user_profile_app_restore_flow.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform; the case answers its own message box.
set_tests_properties(test_user_profile_app_restore_flow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_user_profile_app_restore_flow")

# test_busy_feedback - the app's one busy pattern: BusyStrip, a button's busy state, the busy wait
add_executable(test_busy_feedback
    unit/test_busy_feedback.cpp
)
set_target_properties(test_busy_feedback PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_busy_feedback PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_busy_feedback PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_busy_feedback COMMAND test_busy_feedback
         -o "${TEST_OUTPUT_DIR}/test_busy_feedback.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_busy_feedback")

# test_per_user_customization_dialog - the Customize dialog opens at once and reads its folders
# in the background; the listing keeps the dialog's rules
add_executable(test_per_user_customization_dialog
    unit/test_per_user_customization_dialog.cpp
    ../resources/icons.qrc
)
set_target_properties(test_per_user_customization_dialog PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_per_user_customization_dialog PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_per_user_customization_dialog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_per_user_customization_dialog COMMAND test_per_user_customization_dialog
         -o "${TEST_OUTPUT_DIR}/test_per_user_customization_dialog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_per_user_customization_dialog")

# test_package_matcher - table lookup and name normalization on real display names
add_executable(test_package_matcher
    unit/test_package_matcher.cpp
)
set_target_properties(test_package_matcher PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_package_matcher PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_package_matcher PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_package_matcher COMMAND test_package_matcher
         -o "${TEST_OUTPUT_DIR}/test_package_matcher.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_package_matcher")

# --- Tier 3: Hardware & System ---

# test_drive_scanner - DriveInfo struct, getDrives, lifecycle
add_executable(test_drive_scanner
    unit/test_drive_scanner.cpp
)
set_target_properties(test_drive_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_drive_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_drive_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_drive_scanner COMMAND test_drive_scanner
         -o "${TEST_OUTPUT_DIR}/test_drive_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_drive_scanner")

# test_permission_manager - getOwner, SDDL, stripPermissions, elevation
add_executable(test_permission_manager
    unit/test_permission_manager.cpp
)
set_target_properties(test_permission_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_permission_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_permission_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_permission_manager COMMAND test_permission_manager
         -o "${TEST_OUTPUT_DIR}/test_permission_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_permission_manager")

# test_elevation_manager - isElevated, the UAC decline mapping, error messages
add_executable(test_elevation_manager
    unit/test_elevation_manager.cpp
)
set_target_properties(test_elevation_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevation_manager PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_elevation_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_elevation_manager COMMAND test_elevation_manager
         -o "${TEST_OUTPUT_DIR}/test_elevation_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_elevation_manager")

# test_elevated_pipe_protocol - wire protocol framing, parsing, pipe name generation
add_executable(test_elevated_pipe_protocol
    unit/test_elevated_pipe_protocol.cpp
)
set_target_properties(test_elevated_pipe_protocol PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevated_pipe_protocol PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_elevated_pipe_protocol PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_elevated_pipe_protocol COMMAND test_elevated_pipe_protocol
         -o "${TEST_OUTPUT_DIR}/test_elevated_pipe_protocol.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_elevated_pipe_protocol")

# test_elevated_task_dispatcher - allowlist, dispatch, exception safety, callbacks
add_executable(test_elevated_task_dispatcher
    unit/test_elevated_task_dispatcher.cpp
)
set_target_properties(test_elevated_task_dispatcher PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevated_task_dispatcher PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_elevated_task_dispatcher PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_elevated_task_dispatcher COMMAND test_elevated_task_dispatcher
         -o "${TEST_OUTPUT_DIR}/test_elevated_task_dispatcher.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_elevated_task_dispatcher")

# test_mixed_tier_operations - Phase 3 mixed-tier elevation: PermissionManager
# expected overloads, canReadPath, backup worker signal, task handlers
add_executable(test_mixed_tier_operations
    unit/test_mixed_tier_operations.cpp
)
set_target_properties(test_mixed_tier_operations PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_mixed_tier_operations PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_mixed_tier_operations PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_mixed_tier_operations COMMAND test_mixed_tier_operations
         -o "${TEST_OUTPUT_DIR}/test_mixed_tier_operations.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_mixed_tier_operations")

# test_elevation_ux - Phase 4 shield icon extraction, style tokens
add_executable(test_elevation_ux
    unit/test_elevation_ux.cpp
    ../include/sak/shield_icon.h
    ../resources/icons.qrc
)
set_target_properties(test_elevation_ux PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevation_ux PRIVATE
    sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_elevation_ux PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_elevation_ux COMMAND test_elevation_ux
         -o "${TEST_OUTPUT_DIR}/test_elevation_ux.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_elevation_ux")

# test_elevation_hardening - Phase 5 legacy removal, tier coverage, gate, allowlist, IPC
add_executable(test_elevation_hardening
    unit/test_elevation_hardening.cpp
    ../include/sak/elevation_gate.h
    ../include/sak/elevated_pipe_protocol.h
)
set_target_properties(test_elevation_hardening PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevation_hardening PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_elevation_hardening PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_elevation_hardening COMMAND test_elevation_hardening
         -o "${TEST_OUTPUT_DIR}/test_elevation_hardening.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_elevation_hardening")

# --- Tier 4: Streaming/IO ---

# test_streaming_decompressor - gzip/bzip2/xz lifecycle, byte tracking
add_executable(test_streaming_decompressor
    unit/test_streaming_decompressor.cpp
)
set_target_properties(test_streaming_decompressor PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_streaming_decompressor PRIVATE
    sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_streaming_decompressor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_streaming_decompressor COMMAND test_streaming_decompressor
         -o "${TEST_OUTPUT_DIR}/test_streaming_decompressor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_streaming_decompressor")

# test_logger - initialization, level filtering, file output, thread safety
add_executable(test_logger
    unit/test_logger.cpp
    support/junction_fixture.h
)
set_target_properties(test_logger PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_logger PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_logger PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_logger COMMAND test_logger
         -o "${TEST_OUTPUT_DIR}/test_logger.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_logger")

# test_logger_concurrency - the logger's lock, through an in-memory sink (also the WSL TSan row)
add_executable(test_logger_concurrency
    unit/test_logger_concurrency.cpp
)
set_target_properties(test_logger_concurrency PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_logger_concurrency PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_logger_concurrency PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_logger_concurrency COMMAND test_logger_concurrency
         -o "${TEST_OUTPUT_DIR}/test_logger_concurrency.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_logger_concurrency")

# test_no_follow_fs - junctions never redirect a held directory, a staged write or a tree delete
add_executable(test_no_follow_fs
    unit/test_no_follow_fs.cpp
    support/junction_fixture.h
)
set_target_properties(test_no_follow_fs PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_no_follow_fs PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_no_follow_fs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_no_follow_fs COMMAND test_no_follow_fs
         -o "${TEST_OUTPUT_DIR}/test_no_follow_fs.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_no_follow_fs")

# test_program_integrity - what an elevation accepts from the program folder (security brief 4c/4d)
add_executable(test_program_integrity
    unit/test_program_integrity.cpp
    support/junction_fixture.h
)
set_target_properties(test_program_integrity PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_program_integrity PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_program_integrity PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# It reads the built programs' load configuration (/DEPENDENTLOADFLAG), so they are built first.
add_dependencies(test_program_integrity
    sak_utility sak_elevated_helper sak_apfs_writer_cli sak_hfs_writer_cli)
add_test(NAME test_program_integrity COMMAND test_program_integrity
         -o "${TEST_OUTPUT_DIR}/test_program_integrity.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_program_integrity")

# test_program_resources - every program S.A.K. ships carries the app's icon (its first icon group,
# read from the built file and compared with resources/icon.ico)
add_executable(test_program_resources
    unit/test_program_resources.cpp
)
set_target_properties(test_program_resources PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_program_resources PRIVATE Qt6::Core Qt6::Test ${PLATFORM_LIBS})
target_compile_definitions(test_program_resources PRIVATE
    SAK_APP_ICON_PATH="${CMAKE_SOURCE_DIR}/resources/icon.ico")
add_dependencies(test_program_resources
    sak_utility sak_elevated_helper sak_apfs_writer_cli sak_hfs_writer_cli)
add_test(NAME test_program_resources COMMAND test_program_resources
         -o "${TEST_OUTPUT_DIR}/test_program_resources.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_program_resources")

# test_portable_data_lock - every test whose executable reaches the portable data tree
# (data/config/Utility.ini, data/config/ui_state.ini, and data/ai_sessions, the chat store's
# default root) is in _sak_lock_portable_data_root or runs serially: read from this file and the
# sources, with a short list of exempt modules and reasons
add_executable(test_portable_data_lock
    unit/test_portable_data_lock.cpp
)
set_target_properties(test_portable_data_lock PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_portable_data_lock PRIVATE Qt6::Core Qt6::Test ${PLATFORM_LIBS})
target_compile_definitions(test_portable_data_lock PRIVATE SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME test_portable_data_lock COMMAND test_portable_data_lock
         -o "${TEST_OUTPUT_DIR}/test_portable_data_lock.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_portable_data_lock")

# test_script_types - sak_script_types.dll in Windows PowerShell 5.1 (security brief 4a/4b)
add_executable(test_script_types
    unit/test_script_types.cpp
    support/junction_fixture.h
)
set_target_properties(test_script_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_script_types PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_script_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# The DLL it loads is copied beside the program by sak_utility's post-build step.
add_dependencies(test_script_types sak_utility)
add_test(NAME test_script_types COMMAND test_script_types
         -o "${TEST_OUTPUT_DIR}/test_script_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_script_types")

# test_fat_volumes - the no-follow primitive, the program-file check, the scripts' SafeFiles and
# the AI stores on real FAT32 and exFAT volumes (two small VHDX files it makes and mounts). Needs
# administrator and SAK_TEST_ALLOW_REAL_HARDWARE=1: CI's elevated step runs it, and it skips
# everywhere else. The credential store is compiled from its source with SAK_AI_TEST_HOOKS for its
# path seam, as test_ai_credential_store does.
add_executable(test_fat_volumes
    unit/test_fat_volumes.cpp
    "${SAK_AI_HOOKED_SOURCE_DIR}/ai_credential_store.cpp"
)
set_target_properties(test_fat_volumes PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fat_volumes PRIVATE
    sak_ai_core sak_core sak_foundation
    Qt6::Core Qt6::Test Crypt32 ${PLATFORM_LIBS}
)
target_include_directories(test_fat_volumes PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_fat_volumes PRIVATE SAK_AI_TEST_HOOKS)
# It copies sak_script_types.dll, which sak_utility's post-build step puts beside the program.
add_dependencies(test_fat_volumes sak_utility)
add_test(NAME test_fat_volumes COMMAND test_fat_volumes
         -o "${TEST_OUTPUT_DIR}/test_fat_volumes.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_fat_volumes")

# test_raw_partition_write - the C++ and the scripts' partition writers on real NTFS, FAT32 and
# exFAT partitions (three small VHDX files it makes and mounts): the last sectors are reached and
# a partition in use is refused. Needs administrator and SAK_TEST_ALLOW_REAL_HARDWARE=1: CI's
# elevated step runs it, and it skips everywhere else.
add_executable(test_raw_partition_write
    unit/test_raw_partition_write.cpp
)
set_target_properties(test_raw_partition_write PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_raw_partition_write PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_raw_partition_write PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# It loads sak_script_types.dll, which sak_utility's post-build step puts beside the program.
add_dependencies(test_raw_partition_write sak_utility)
add_test(NAME test_raw_partition_write COMMAND test_raw_partition_write
         -o "${TEST_OUTPUT_DIR}/test_raw_partition_write.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_raw_partition_write")

# ============================================================================
# Unit Tests - Offline Deployment
# ============================================================================

# test_install_script_parser - PowerShell install script parsing
add_executable(test_install_script_parser
    unit/test_install_script_parser.cpp
)
set_target_properties(test_install_script_parser PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_install_script_parser PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_install_script_parser PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_install_script_parser COMMAND test_install_script_parser
         -o "${TEST_OUTPUT_DIR}/test_install_script_parser.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_install_script_parser")

# test_script_rewriter - URL replacement for offline deployment
add_executable(test_script_rewriter
    unit/test_script_rewriter.cpp
    support/junction_fixture.h
)
set_target_properties(test_script_rewriter PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_script_rewriter PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_script_rewriter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_script_rewriter COMMAND test_script_rewriter
         -o "${TEST_OUTPUT_DIR}/test_script_rewriter.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_script_rewriter")

# test_package_list_manager - curated package lists and presets
add_executable(test_package_list_manager
    unit/test_package_list_manager.cpp
    support/junction_fixture.h
)
set_target_properties(test_package_list_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_package_list_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_package_list_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_package_list_manager COMMAND test_package_list_manager
         -o "${TEST_OUTPUT_DIR}/test_package_list_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_package_list_manager")

# test_vulnerability_scanner - vulnerability source parsing and product matching
add_executable(test_vulnerability_scanner
    unit/test_vulnerability_scanner.cpp
    support/junction_fixture.h
)
set_target_properties(test_vulnerability_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_vulnerability_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_vulnerability_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_vulnerability_scanner COMMAND test_vulnerability_scanner
         -o "${TEST_OUTPUT_DIR}/test_vulnerability_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_vulnerability_scanner")

# test_nuget_version_range --- pure NuGet version + version-range primitives (B10-25)
add_executable(test_nuget_version_range
    unit/test_nuget_version_range.cpp
)
set_target_properties(test_nuget_version_range PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_nuget_version_range PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_nuget_version_range PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_nuget_version_range COMMAND test_nuget_version_range
         -o "${TEST_OUTPUT_DIR}/test_nuget_version_range.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_nuget_version_range")

# test_nuget_dependency_resolver --- transitive resolution e2e (B10-25/B10-28)
add_executable(test_nuget_dependency_resolver
    unit/test_nuget_dependency_resolver.cpp
)
set_target_properties(test_nuget_dependency_resolver PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_nuget_dependency_resolver PRIVATE
    sak_core
    Qt6::Core Qt6::Test Qt6::Xml ${PLATFORM_LIBS}
)
target_include_directories(test_nuget_dependency_resolver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_nuget_dependency_resolver COMMAND test_nuget_dependency_resolver
         -o "${TEST_OUTPUT_DIR}/test_nuget_dependency_resolver.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_nuget_dependency_resolver")

# test_offline_package_search - offline deploy search workflow, dedup, data flow
add_executable(test_offline_package_search
    unit/test_offline_package_search.cpp
)
set_target_properties(test_offline_package_search PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_offline_package_search PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network Qt6::Xml Qt6::Widgets ${PLATFORM_LIBS}
)
target_include_directories(test_offline_package_search PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_offline_package_search COMMAND test_offline_package_search
         -o "${TEST_OUTPUT_DIR}/test_offline_package_search.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_offline_package_search")

# ============================================================================
# Integration Tests
# ============================================================================

# Integration test: UUP Conversion Pipeline
add_executable(test_uup_conversion_pipeline
    integration/test_uup_conversion_pipeline.cpp
)

set_target_properties(test_uup_conversion_pipeline PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_uup_conversion_pipeline PRIVATE
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_uup_conversion_pipeline PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_uup_conversion_pipeline
         COMMAND test_uup_conversion_pipeline
         -o "${TEST_OUTPUT_DIR}/test_uup_conversion_pipeline.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added integration test: test_uup_conversion_pipeline")

# ============================================================================
# Unit Tests - Quick Actions
# ============================================================================

# test_action_factory - Action metadata, category distribution, initial state
add_executable(test_action_factory
    unit/actions/test_action_factory.cpp
)

set_target_properties(test_action_factory PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_action_factory PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_action_factory PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_action_factory
         COMMAND test_action_factory
         -o "${TEST_OUTPUT_DIR}/test_action_factory.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_action_factory")

# test_backup_bitlocker_keys_action -- B6 fail-closed seams (recovery-key gate,
# unique backup dir, key-protector parse-failure signal, password accounting)
add_executable(test_backup_bitlocker_keys_action
    unit/actions/test_backup_bitlocker_keys_action.cpp
    support/junction_fixture.h
)

set_target_properties(test_backup_bitlocker_keys_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_backup_bitlocker_keys_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_backup_bitlocker_keys_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_backup_bitlocker_keys_action
         COMMAND test_backup_bitlocker_keys_action
         -o "${TEST_OUTPUT_DIR}/test_backup_bitlocker_keys_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_backup_bitlocker_keys_action")

# test_verify_system_files_action -- B6-07/08 pure seams (DISM corruption
# detection must not fire on a clean machine; SFC temp filename is unique)
add_executable(test_verify_system_files_action
    unit/actions/test_verify_system_files_action.cpp
)

set_target_properties(test_verify_system_files_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_verify_system_files_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_verify_system_files_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_verify_system_files_action
         COMMAND test_verify_system_files_action
         -o "${TEST_OUTPUT_DIR}/test_verify_system_files_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_verify_system_files_action")

# test_check_disk_errors_action -- B6-09/10 pure seams (check is read-only; the
# outcome aggregates every drive, not just one that succeeded)
add_executable(test_check_disk_errors_action
    unit/actions/test_check_disk_errors_action.cpp
)

set_target_properties(test_check_disk_errors_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_check_disk_errors_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_check_disk_errors_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

# It runs the removable drive's read-only check, which loads sak_script_types.dll, against
# stand-ins; sak_utility's post-build step puts the DLL beside the program.
add_dependencies(test_check_disk_errors_action sak_utility)

add_test(NAME test_check_disk_errors_action
         COMMAND test_check_disk_errors_action
         -o "${TEST_OUTPUT_DIR}/test_check_disk_errors_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_check_disk_errors_action")

# test_microsoft_defender_action -- MpCmdRun result mapping (clean / threats need attention /
# failure), the platform-folder resolution rule, and the shared elevated-helper task mapping
add_executable(test_microsoft_defender_action
    unit/actions/test_microsoft_defender_action.cpp
)
set_target_properties(test_microsoft_defender_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_microsoft_defender_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_microsoft_defender_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_microsoft_defender_action
         COMMAND test_microsoft_defender_action
         -o "${TEST_OUTPUT_DIR}/test_microsoft_defender_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_microsoft_defender_action")

# test_reset_network_action -- B6-12/13 pure seams (adapter reset fails closed;
# a timed-out / non-zero step counts as a failure for the final verdict), and the whole reset run
# against faked processes answering with the real netsh output (fix round S)
add_executable(test_reset_network_action
    unit/actions/test_reset_network_action.cpp
)

set_target_properties(test_reset_network_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_reset_network_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_reset_network_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_reset_network_action PRIVATE
    SAK_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)

add_test(NAME test_reset_network_action
         COMMAND test_reset_network_action
         -o "${TEST_OUTPUT_DIR}/test_reset_network_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_reset_network_action")

# test_generate_system_report_action -- B6-15 pure seams (a failed collector is
# surfaced; a saved-but-empty report is not reported as success)
add_executable(test_generate_system_report_action
    unit/actions/test_generate_system_report_action.cpp
    support/junction_fixture.h
)

set_target_properties(test_generate_system_report_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_generate_system_report_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_generate_system_report_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_generate_system_report_action
         COMMAND test_generate_system_report_action
         -o "${TEST_OUTPUT_DIR}/test_generate_system_report_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_generate_system_report_action")

# test_screenshot_settings_action -- B6-17 report seams (write failure surfaced;
# report path advertised only when the file was actually written)
add_executable(test_screenshot_settings_action
    unit/actions/test_screenshot_settings_action.cpp
    support/junction_fixture.h
)

set_target_properties(test_screenshot_settings_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_screenshot_settings_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Gui
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_screenshot_settings_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_screenshot_settings_action
         COMMAND test_screenshot_settings_action
         -o "${TEST_OUTPUT_DIR}/test_screenshot_settings_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

target_compile_definitions(test_screenshot_settings_action PRIVATE
    SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
message(STATUS "Added unit test: test_screenshot_settings_action")

# test_optimize_power_settings_action -- B6-18 pure seam (already-optimized is
# decided by GUID, not a name substring)
add_executable(test_optimize_power_settings_action
    unit/actions/test_optimize_power_settings_action.cpp
)

set_target_properties(test_optimize_power_settings_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_optimize_power_settings_action PRIVATE
    sak_core sak_foundation
    Qt6::Core
    Qt6::Test
    Qt6::Widgets
    ${PLATFORM_LIBS}
)

target_include_directories(test_optimize_power_settings_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_test(NAME test_optimize_power_settings_action
         COMMAND test_optimize_power_settings_action
         -o "${TEST_OUTPUT_DIR}/test_optimize_power_settings_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_optimize_power_settings_action")

# test_file_explorer_archive_service -- B6-19 exclusive-create (compress does not
# clobber an existing output; compress/extract round trip still works)
add_executable(test_file_explorer_archive_service
    unit/test_file_explorer_archive_service.cpp
    # With SAK_CORE_TEST_HOOKS: the suite lowers the zip entry limit, so it reaches it with a few
    # folders instead of 65,535 on disk.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/file_explorer_archive_service.cpp
)

set_target_properties(test_file_explorer_archive_service PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)

target_link_libraries(test_file_explorer_archive_service PRIVATE
    sak_core
    Qt6::Core
    Qt6::CorePrivate
    Qt6::Test
    ${PLATFORM_LIBS}
)

target_include_directories(test_file_explorer_archive_service PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_file_explorer_archive_service PRIVATE SAK_CORE_TEST_HOOKS)

add_test(NAME test_file_explorer_archive_service
         COMMAND test_file_explorer_archive_service
         -o "${TEST_OUTPUT_DIR}/test_file_explorer_archive_service.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

message(STATUS "Added unit test: test_file_explorer_archive_service")

# ============================================================================
# Unit Tests - Enterprise Hardening Sprint (TST-02, TST-04, TST-05, TST-10, TST-11)
# ============================================================================

# test_flash_types - FlashProgress arithmetic, FlashResult checks (TST-02)
add_executable(test_flash_types
    unit/test_flash_types.cpp
)
set_target_properties(test_flash_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flash_types PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_flash_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flash_types COMMAND test_flash_types
         -o "${TEST_OUTPUT_DIR}/test_flash_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flash_types")

# test_image_flasher_panel - the guards on entering a destructive write: the Flash
# button must require BOTH an image and a target, and a rejected image must select
# nothing. Runs offscreen.
add_executable(test_image_flasher_panel
    unit/test_image_flasher_panel.cpp
    ../resources/icons.qrc
    # With SAK_CORE_TEST_HOOKS: the suite can make the install-image check fail, as it does with
    # the bundled 7-Zip missing, which a build tree that has 7-Zip cannot otherwise reach.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/windows_usb_creator_extract.cpp
)
set_target_properties(test_image_flasher_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_flasher_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_image_flasher_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_image_flasher_panel PRIVATE SAK_CORE_TEST_HOOKS)
add_test(NAME test_image_flasher_panel COMMAND test_image_flasher_panel
         -o "${TEST_OUTPUT_DIR}/test_image_flasher_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_image_flasher_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_image_flasher_panel")

# test_diagnostic_benchmark_panel - the thermal readout polls only while the panel is shown,
# in every run mode (smoke and audit no longer skip it), and the System Inventory Report asks
# where to save and names the file it wrote. Runs offscreen; each show launches one real,
# read-only sensor query, and the report runs its real read-only collectors.
add_executable(test_diagnostic_benchmark_panel
    unit/test_diagnostic_benchmark_panel.cpp
    ../resources/icons.qrc
)
set_target_properties(test_diagnostic_benchmark_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_diagnostic_benchmark_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_diagnostic_benchmark_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_diagnostic_benchmark_panel COMMAND test_diagnostic_benchmark_panel
         -o "${TEST_OUTPUT_DIR}/test_diagnostic_benchmark_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_diagnostic_benchmark_panel")

# test_detachable_log_window - the log window opens on-screen beside a maximized main window,
# opens without taking focus, and is not rebuilt while hidden. Runs offscreen.
add_executable(test_detachable_log_window
    unit/test_detachable_log_window.cpp
)
set_target_properties(test_detachable_log_window PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_detachable_log_window PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_detachable_log_window PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_detachable_log_window COMMAND test_detachable_log_window
         -o "${TEST_OUTPUT_DIR}/test_detachable_log_window.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_detachable_log_window")

# test_panel_chrome - a panel's status section in the main window's status bar and its actions in
# the Log footer row (sak::PanelChrome): the strip's budget (legend, then secondaries, then the
# primary elides), the deepest visible chrome wins, and a wrapper's row shows its active sub-tab's
# actions in role order. Runs offscreen.
add_executable(test_panel_chrome
    unit/test_panel_chrome.cpp
)
set_target_properties(test_panel_chrome PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_panel_chrome PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_panel_chrome PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_panel_chrome COMMAND test_panel_chrome
         -o "${TEST_OUTPUT_DIR}/test_panel_chrome.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_panel_chrome PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_panel_chrome")

# test_location_picker - the location row of File Organizer, Duplicate Finder and Advanced Search
# (sak::LocationPicker): its actions at the top of its list under a separator, an action never
# left as the chosen value, the quick targets read again as the list opens without holding the
# window (fake sources), typed paths, and every case of the target list it replaced. Offscreen.
add_executable(test_location_picker
    unit/test_location_picker.cpp
)
set_target_properties(test_location_picker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_location_picker PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_location_picker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_location_picker COMMAND test_location_picker
         -o "${TEST_OUTPUT_DIR}/test_location_picker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_location_picker PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_location_picker")

# test_multi_select_menu - a multi-select menu (sak::MultiSelectMenu) stays open while its check
# boxes are toggled, closes on Esc, a command or its button, and its button reads "Label (N)".
# Offscreen.
add_executable(test_multi_select_menu
    unit/test_multi_select_menu.cpp
)
set_target_properties(test_multi_select_menu PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_multi_select_menu PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_multi_select_menu PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_multi_select_menu COMMAND test_multi_select_menu
         -o "${TEST_OUTPUT_DIR}/test_multi_select_menu.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_multi_select_menu PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_multi_select_menu")

# test_advanced_search_panel - Advanced Search's Regex Patterns menu stays open while toggled,
# counts its choices on its button and keeps them for the search; its location is one
# sak::LocationPicker row. Offscreen.
add_executable(test_advanced_search_panel
    unit/test_advanced_search_panel.cpp
    ../resources/icons.qrc
)
set_target_properties(test_advanced_search_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_search_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Concurrent Qt6::Widgets Qt6::Test ZLIB::ZLIB sak_lzfse
    ${PLATFORM_LIBS}
)
target_include_directories(test_advanced_search_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_search_panel COMMAND test_advanced_search_panel
         -o "${TEST_OUTPUT_DIR}/test_advanced_search_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_advanced_search_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_advanced_search_panel")

# test_advanced_uninstall_panel - a program's install-folder size is measured only on demand,
# off the GUI thread, and cached; the program list shows the registry's EstimatedSize. Offscreen.
add_executable(test_advanced_uninstall_panel
    unit/test_advanced_uninstall_panel.cpp
    ../resources/icons.qrc
)
set_target_properties(test_advanced_uninstall_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_uninstall_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_advanced_uninstall_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_uninstall_panel COMMAND test_advanced_uninstall_panel
         -o "${TEST_OUTPUT_DIR}/test_advanced_uninstall_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_advanced_uninstall_panel")

# test_email_file_scanner_dialog - the email file scanner looks in every writable drive's
# Backups folders, the system drive included (C: used to be skipped). Reads drive roots only.
add_executable(test_email_file_scanner_dialog
    unit/test_email_file_scanner_dialog.cpp
)
set_target_properties(test_email_file_scanner_dialog PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_file_scanner_dialog PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_email_file_scanner_dialog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_file_scanner_dialog COMMAND test_email_file_scanner_dialog
         -o "${TEST_OUTPUT_DIR}/test_email_file_scanner_dialog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_file_scanner_dialog")

# test_quick_action_panels - drives each panel's quick-action flow (Backup and Restore, Diagnostics,
# Network): click, confirmation, folder choice, run, progress and completion, through a real
# QuickActionController with fake actions and a fake elevated-helper broker, so nothing touches
# the system. Compiles the controller with SAK_CORE_TEST_HOOKS for the broker factory.
add_executable(test_quick_action_panels
    unit/test_quick_action_panels.cpp
    ${SAK_CORE_QUICK_ACTION_TEST_HOOK_SOURCES}
    ../resources/icons.qrc
)
set_target_properties(test_quick_action_panels PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_compile_definitions(test_quick_action_panels PRIVATE SAK_CORE_TEST_HOOKS)
target_link_libraries(test_quick_action_panels PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_quick_action_panels PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_quick_action_panels COMMAND test_quick_action_panels
         -o "${TEST_OUTPUT_DIR}/test_quick_action_panels.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_quick_action_panels")

# test_network_diagnostic_panel - the panel's start-up adapter scan runs in every run mode (smoke
# and audit no longer skip it), off the GUI thread, and teardown joins it. Offscreen; each panel
# runs one real, read-only adapter enumeration.
add_executable(test_network_diagnostic_panel
    unit/test_network_diagnostic_panel.cpp
    support/junction_fixture.h
    ../resources/icons.qrc
)
set_target_properties(test_network_diagnostic_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_diagnostic_panel PRIVATE
    sak_gui sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Test
    ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_network_diagnostic_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_network_diagnostic_panel PRIVATE
    SAK_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
add_test(NAME test_network_diagnostic_panel COMMAND test_network_diagnostic_panel
         -o "${TEST_OUTPUT_DIR}/test_network_diagnostic_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_diagnostic_panel")

# test_flasher_policy - pure decisions behind the Image Flasher settings:
# the large-drive warning threshold and the concurrent-write ceiling.
add_executable(test_flasher_policy
    unit/test_flasher_policy.cpp
    ../include/sak/flasher_policy.h
)
set_target_properties(test_flasher_policy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flasher_policy PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_flasher_policy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flasher_policy COMMAND test_flasher_policy
         -o "${TEST_OUTPUT_DIR}/test_flasher_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flasher_policy")

# test_quick_action - QuickAction static helpers and base class (TST-10)
add_executable(test_quick_action
    unit/test_quick_action.cpp
)
set_target_properties(test_quick_action PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_quick_action PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_quick_action PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_quick_action COMMAND test_quick_action
         -o "${TEST_OUTPUT_DIR}/test_quick_action.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_quick_action")

# test_user_profile_types - Serialization round-trips (TST-05)
add_executable(test_user_profile_types
    unit/test_user_profile_types.cpp
)
set_target_properties(test_user_profile_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_profile_types PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_user_profile_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_profile_types COMMAND test_user_profile_types
         -o "${TEST_OUTPUT_DIR}/test_user_profile_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_user_profile_types")

# test_duplicate_finder_worker - Duplicate detection with temp files (TST-11)
add_executable(test_duplicate_finder_worker
    unit/test_duplicate_finder_worker.cpp
)
set_target_properties(test_duplicate_finder_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_duplicate_finder_worker PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test Qt6::Concurrent ZLIB::ZLIB sak_lzfse ${PLATFORM_LIBS}
)
target_include_directories(test_duplicate_finder_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_duplicate_finder_worker COMMAND test_duplicate_finder_worker
         -o "${TEST_OUTPUT_DIR}/test_duplicate_finder_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_duplicate_finder_worker")

# test_organizer_worker - File categorization and undo (TST-11)
add_executable(test_organizer_worker
    unit/test_organizer_worker.cpp
)
set_target_properties(test_organizer_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_organizer_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Concurrent ${PLATFORM_LIBS}
)
target_include_directories(test_organizer_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_organizer_worker COMMAND test_organizer_worker
         -o "${TEST_OUTPUT_DIR}/test_organizer_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_organizer_worker")

# test_organizer_panel - the File Organizer's Preview and Organize Files buttons
add_executable(test_organizer_panel
    unit/test_organizer_panel.cpp
    ../resources/icons.qrc
)
set_target_properties(test_organizer_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_organizer_panel PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test
    ${PLATFORM_LIBS}
)
target_include_directories(test_organizer_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_organizer_panel COMMAND test_organizer_panel
         -o "${TEST_OUTPUT_DIR}/test_organizer_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_organizer_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_organizer_panel")

# test_app_installation_worker - Job filtering, stats, state management (TST-03)
add_executable(test_app_installation_worker
    unit/test_app_installation_worker.cpp
)
set_target_properties(test_app_installation_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_installation_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Concurrent Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_app_installation_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_installation_worker COMMAND test_app_installation_worker
         -o "${TEST_OUTPUT_DIR}/test_app_installation_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_app_installation_worker")

# test_app_installation_busy - pure predicate seam for the App Installation panel's single
# in-flight authority: the online Chocolatey install path and the offline deployment path are
# mutually exclusive, so one predicate answers for both entry points and both control groups.
add_executable(test_app_installation_busy
    unit/test_app_installation_busy.cpp
)
set_target_properties(test_app_installation_busy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_installation_busy PRIVATE
    sak_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_app_installation_busy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_installation_busy COMMAND test_app_installation_busy
         -o "${TEST_OUTPUT_DIR}/test_app_installation_busy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_app_installation_busy")

# test_user_profile_restore_worker - Restore flow, conflict resolution, signals (TST-06)
add_executable(test_user_profile_restore_worker
    unit/test_user_profile_restore_worker.cpp
    support/junction_fixture.h
)
set_target_properties(test_user_profile_restore_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_profile_restore_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_user_profile_restore_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_profile_restore_worker COMMAND test_user_profile_restore_worker
         -o "${TEST_OUTPUT_DIR}/test_user_profile_restore_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_user_profile_restore_worker")

# test_user_profile_round_trip - a real backup restored by the real restore worker
add_executable(test_user_profile_round_trip
    unit/test_user_profile_round_trip.cpp
)
set_target_properties(test_user_profile_round_trip PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_profile_round_trip PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_user_profile_round_trip PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_profile_round_trip COMMAND test_user_profile_round_trip
         -o "${TEST_OUTPUT_DIR}/test_user_profile_round_trip.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_user_profile_round_trip")

# test_app_data_sources - what the Application Data pages offer, and what a backup holds
add_executable(test_app_data_sources
    unit/test_app_data_sources.cpp
)
set_target_properties(test_app_data_sources PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_data_sources PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_app_data_sources PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_data_sources COMMAND test_app_data_sources
         -o "${TEST_OUTPUT_DIR}/test_app_data_sources.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_app_data_sources")

# test_windows_usb_creator - Input validation, BUG-09 disk number injection (TST-07)
add_executable(test_windows_usb_creator
    unit/test_windows_usb_creator.cpp
)
set_target_properties(test_windows_usb_creator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_usb_creator PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_windows_usb_creator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_windows_usb_creator COMMAND test_windows_usb_creator
         -o "${TEST_OUTPUT_DIR}/test_windows_usb_creator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_windows_usb_creator")

# test_flash_worker - Structs, validation, early-exit paths, cancellation (TST-09)
add_executable(test_flash_worker
    unit/test_flash_worker.cpp
    # Compiled here with SAK_CORE_TEST_HOOKS, which lets the suite run the real write and
    # verification loops against an ordinary file.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/threading/flash_worker.cpp
)
set_target_properties(test_flash_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flash_worker PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_compile_definitions(test_flash_worker PRIVATE
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
    SAK_CORE_TEST_HOOKS
)
target_include_directories(test_flash_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flash_worker COMMAND test_flash_worker
         -o "${TEST_OUTPUT_DIR}/test_flash_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flash_worker")

# ============================================================================
# Unit Tests - Phase 8: Expanded Test Coverage
# ============================================================================

# test_keep_awake -- KeepAwake refcount / guard lifetime (P06-08 overlap)
add_executable(test_keep_awake
    unit/test_keep_awake.cpp
)
set_target_properties(test_keep_awake PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_keep_awake PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_keep_awake PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_keep_awake COMMAND test_keep_awake
         -o "${TEST_OUTPUT_DIR}/test_keep_awake.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_keep_awake")

# test_quick_action_controller - the application's one quick-action controller: per-run context
# (each run's own output folder and owner), queueing, per-owner cancel, the elevated-helper broker
# it owns (faked through the SAK_CORE_TEST_HOOKS broker factory), and bounded teardown.
add_executable(test_quick_action_controller
    unit/test_quick_action_controller.cpp
    ${SAK_CORE_QUICK_ACTION_TEST_HOOK_SOURCES}
)
target_compile_definitions(test_quick_action_controller PRIVATE SAK_CORE_TEST_HOOKS)
set_target_properties(test_quick_action_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_quick_action_controller PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_quick_action_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_quick_action_controller COMMAND test_quick_action_controller
         -o "${TEST_OUTPUT_DIR}/test_quick_action_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_quick_action_controller")

# test_migration_report - entries, bounds-checked access, counts
add_executable(test_migration_report
    unit/test_migration_report.cpp
)
set_target_properties(test_migration_report PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_migration_report PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Concurrent Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_migration_report PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_migration_report COMMAND test_migration_report
         -o "${TEST_OUTPUT_DIR}/test_migration_report.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_migration_report")

# test_flash_coordinator - defaults, config, guards, cancel safety
add_executable(test_flash_coordinator
    unit/test_flash_coordinator.cpp
)
set_target_properties(test_flash_coordinator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_flash_coordinator PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_compile_definitions(test_flash_coordinator PRIVATE
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
)
target_include_directories(test_flash_coordinator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_flash_coordinator COMMAND test_flash_coordinator
         -o "${TEST_OUTPUT_DIR}/test_flash_coordinator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_flash_coordinator")

# test_user_profile_backup_worker - construction, initial state, cancel
add_executable(test_user_profile_backup_worker
    unit/test_user_profile_backup_worker.cpp
)
set_target_properties(test_user_profile_backup_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_profile_backup_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB ${PLATFORM_LIBS}
)
target_include_directories(test_user_profile_backup_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_profile_backup_worker COMMAND test_user_profile_backup_worker
         -o "${TEST_OUTPUT_DIR}/test_user_profile_backup_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_user_profile_backup_worker")

# test_uup_dump_api --- channel/ring maps, entry safety, SHA-1 validation (B10-20)
add_executable(test_uup_dump_api
    unit/test_uup_dump_api.cpp
)
set_target_properties(test_uup_dump_api PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_uup_dump_api PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_uup_dump_api PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_uup_dump_api COMMAND test_uup_dump_api
         -o "${TEST_OUTPUT_DIR}/test_uup_dump_api.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_uup_dump_api")

# test_uup_iso_builder - phase defaults, cancel, weight constants
add_executable(test_uup_iso_builder
    unit/test_uup_iso_builder.cpp
    support/bundled_aria2c.h
    support/loopback_http_server.h
)
set_target_properties(test_uup_iso_builder PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_uup_iso_builder PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_uup_iso_builder PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# With SAK_CORE_TEST_HOOKS: the builder's test-only members (inline, in the header) hand it
# aria2c's and the converter's output as its process readers would, and each tool's exit as its
# finished() signal would, so the suite reads progress, failures and the finished-ISO checks with
# no process started. The aria2c that ships is started with the builder's own arguments against a
# loopback server.
target_compile_definitions(test_uup_iso_builder PRIVATE
    SAK_CORE_TEST_HOOKS
    SAK_ARIA2C_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../tools/uup/aria2c.exe"
)
add_test(NAME test_uup_iso_builder COMMAND test_uup_iso_builder
         -o "${TEST_OUTPUT_DIR}/test_uup_iso_builder.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_uup_iso_builder")

# test_uup_iso_build_live - a real UUP build and DISM's reading of the finished ISO (v0.9.4): the
# proof that the ISO is the build that was chosen. Opt-in only (about 9 GB down, 40 GB free, an
# elevated session, one to two hours), so built but never registered with CTest; tests/README.md
# says how a test PC runs it.
add_executable(test_uup_iso_build_live unit/test_uup_iso_build_live.cpp)
set_target_properties(test_uup_iso_build_live PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_uup_iso_build_live PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network ${PLATFORM_LIBS}
)
target_include_directories(test_uup_iso_build_live PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

# test_all_actions_metadata - per-action expected values, cancel behavior
add_executable(test_all_actions_metadata
    unit/actions/test_all_actions_metadata.cpp
)

set_target_properties(test_all_actions_metadata PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_all_actions_metadata PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Widgets ${PLATFORM_LIBS}
)
target_include_directories(test_all_actions_metadata PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_all_actions_metadata COMMAND test_all_actions_metadata
         -o "${TEST_OUTPUT_DIR}/test_all_actions_metadata.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_all_actions_metadata")

# ============================================================================
# Unit Tests - Advanced Search Panel
# ============================================================================

# test_advanced_search_types - struct defaults, extension sets, value semantics
add_executable(test_advanced_search_types
    unit/test_advanced_search_types.cpp
)
set_target_properties(test_advanced_search_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_search_types PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_advanced_search_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_search_types COMMAND test_advanced_search_types
         -o "${TEST_OUTPUT_DIR}/test_advanced_search_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_advanced_search_types")

# test_regex_pattern_library - built-in/custom patterns, enable/disable, CRUD, combined
add_executable(test_regex_pattern_library
    unit/test_regex_pattern_library.cpp
    support/junction_fixture.h
)
set_target_properties(test_regex_pattern_library PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_regex_pattern_library PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_regex_pattern_library PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_regex_pattern_library COMMAND test_regex_pattern_library
         -o "${TEST_OUTPUT_DIR}/test_regex_pattern_library.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_regex_pattern_library")

# test_advanced_search_worker - regex compilation, text/metadata/archive/binary search
add_executable(test_advanced_search_worker
    unit/test_advanced_search_worker.cpp
)
set_target_properties(test_advanced_search_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_search_worker PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ZLIB::ZLIB sak_lzfse
)
target_include_directories(test_advanced_search_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_search_worker COMMAND test_advanced_search_worker
         -o "${TEST_OUTPUT_DIR}/test_advanced_search_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_advanced_search_worker")

# test_image_magic - a picture's type from its magic bytes (PNG, JPEG, GIF, WebP, BMP), lookalikes refused
add_executable(test_image_magic
    unit/test_image_magic.cpp
)
set_target_properties(test_image_magic PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_magic PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_image_magic PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_image_magic COMMAND test_image_magic
         -o "${TEST_OUTPUT_DIR}/test_image_magic.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_image_magic")

# test_drive_root_type - a path's drive type, and which drive types are this PC's own volumes
add_executable(test_drive_root_type
    unit/test_drive_root_type.cpp
)
set_target_properties(test_drive_root_type PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_drive_root_type PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_drive_root_type PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_drive_root_type COMMAND test_drive_root_type
         -o "${TEST_OUTPUT_DIR}/test_drive_root_type.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_drive_root_type")

# test_advanced_search_controller - state machine, history, preferences, lifecycle
add_executable(test_advanced_search_controller
    unit/test_advanced_search_controller.cpp
)
set_target_properties(test_advanced_search_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_search_controller PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ZLIB::ZLIB sak_lzfse
)
target_include_directories(test_advanced_search_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_search_controller COMMAND test_advanced_search_controller
         -o "${TEST_OUTPUT_DIR}/test_advanced_search_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_advanced_search_controller")

# ============================================================================
# Unit Tests - Advanced Uninstall Panel
# ============================================================================

# test_email_html_sanitizer --- the active-content sanitizer the HTML/PDF export writers and the
# PST plain-text rendering use (the data:-only resource rule moved to test_email_safe_text_browser
# with the browser that applies it). Asserted
# against a realistic hostile newsletter, including a control that ordinary formatting (bold,
# lists, tables, inline colors) survives. Pure string/QUrl logic, no display.
add_executable(test_email_html_sanitizer
    unit/test_email_html_sanitizer.cpp
)
set_target_properties(test_email_html_sanitizer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_html_sanitizer PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_email_html_sanitizer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_html_sanitizer COMMAND test_email_html_sanitizer
         -o "${TEST_OUTPUT_DIR}/test_email_html_sanitizer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_html_sanitizer")

# test_rich_text_safety --- the shared seam that neutralizes untrusted text before it reaches a Qt
# rich-text sink (tooltips and QTextEdit::append have no plain-text mode). Pure string logic:
# markup in a registry program name, a file name off a raw image, or AI output must come out as
# literal characters, and the wrapper -- not the value -- must be what selects rich text.
add_executable(test_rich_text_safety
    unit/test_rich_text_safety.cpp
)
set_target_properties(test_rich_text_safety PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_rich_text_safety PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_rich_text_safety PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_rich_text_safety COMMAND test_rich_text_safety
         -o "${TEST_OUTPUT_DIR}/test_rich_text_safety.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_rich_text_safety")

# test_apfs_free_queue_guard --- F25: an APFS free-queue record schedules ghost blocks for reuse,
# so a record covering live container metadata hands the allocator the checkpoint ring or the
# internal pool and the next allocation destroys them. The guard is pure interval arithmetic, and
# it was written WRONG three times -- each a false-close that rejected a legitimate commit, each
# caught only by a full build plus the container round-trip tests. Pinned here from both sides so
# the next attempt fails in seconds instead.
add_executable(test_apfs_free_queue_guard
    unit/test_apfs_free_queue_guard.cpp
)
set_target_properties(test_apfs_free_queue_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_apfs_free_queue_guard PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_apfs_free_queue_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_apfs_free_queue_guard COMMAND test_apfs_free_queue_guard
         -o "${TEST_OUTPUT_DIR}/test_apfs_free_queue_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_apfs_free_queue_guard")

# test_elevated_probe_retry --- which elevated raw-probe failures end the storage scan's elevated
# probes (include/sak/elevated_probe_retry.h, header-only, lifted out of
# storage_inventory_worker.cpp unchanged). The helper's texts became US English ("Task canceled",
# "Raw probe canceled") while older text says "cancelled": both must stop the retries, and a
# timeout must not. Pure string logic: no broker, no helper, no disk.
add_executable(test_elevated_probe_retry
    unit/test_elevated_probe_retry.cpp
)
set_target_properties(test_elevated_probe_retry PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_elevated_probe_retry PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_elevated_probe_retry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_elevated_probe_retry COMMAND test_elevated_probe_retry
         -o "${TEST_OUTPUT_DIR}/test_elevated_probe_retry.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_elevated_probe_retry")

# test_backup_destination_guard --- fail-closed screen for the user-profile backup destination:
# whitespace-only text, relative paths, and folders that overlap a selected source profile are
# refused outright (header-only guard; pure string/path logic, no filesystem access). Windows-only
# because absoluteness and case-insensitive path comparison are platform behavior.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_backup_destination_guard.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_backup_destination_guard.cpp")
endif()
    add_executable(test_backup_destination_guard
        unit/test_backup_destination_guard.cpp
    )
    set_target_properties(test_backup_destination_guard PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_backup_destination_guard PRIVATE
        Qt6::Core Qt6::Test
    )
    target_include_directories(test_backup_destination_guard PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_backup_destination_guard COMMAND test_backup_destination_guard
             -o "${TEST_OUTPUT_DIR}/test_backup_destination_guard.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(STATUS "Added unit test: test_backup_destination_guard")

# test_leftover_cleanup_guard --- fail-closed target screens behind software.clean_leftovers
# (header-only guard; pure, no filesystem/registry mutation).
add_executable(test_leftover_cleanup_guard
    unit/test_leftover_cleanup_guard.cpp
)
set_target_properties(test_leftover_cleanup_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_leftover_cleanup_guard PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_leftover_cleanup_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_leftover_cleanup_guard COMMAND test_leftover_cleanup_guard
         -o "${TEST_OUTPUT_DIR}/test_leftover_cleanup_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_leftover_cleanup_guard")

# test_win32_mcp_server --- native win32 MCP server: JSON-RPC dispatch + tool catalog/invocation
# (Windows only; shcore for GetDpiForMonitor in list_monitors).
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_win32_mcp_server.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_win32_mcp_server.cpp")
endif()
    # The dispatch now references BrowserControl (browser_* tools merged into
    # tools/list and routed on tools/call), so the server test links the browser
    # facade and its transitive transport/session/contract deps.
    add_executable(test_win32_mcp_server
        unit/test_win32_mcp_server.cpp
    )
    set_target_properties(test_win32_mcp_server PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_win32_mcp_server PRIVATE
        sak_win32mcp
        Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS} shcore gdi32 user32 runtimeobject
    )
    target_include_directories(test_win32_mcp_server PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_win32_mcp_server COMMAND test_win32_mcp_server
             -o "${TEST_OUTPUT_DIR}/test_win32_mcp_server.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(STATUS "Added unit test: test_win32_mcp_server")

# test_browser_contract --- pure DOM-snapshot renderer + browser tool catalog + tool->extension
# command translation. OS-agnostic (Qt Core only, no windows.h), so it builds and runs on any host.
add_executable(test_browser_contract
    unit/test_browser_contract.cpp
)
set_target_properties(test_browser_contract PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_browser_contract PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test
)
target_include_directories(test_browser_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_browser_contract COMMAND test_browser_contract
         -o "${TEST_OUTPUT_DIR}/test_browser_contract.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_browser_contract")

# test_native_messaging --- the Chrome native-messaging frame codec the relay uses, and the
# bridge protocol number. OS-agnostic (Qt Core only), so it builds and runs on any host.
add_executable(test_native_messaging
    unit/test_native_messaging.cpp
)
set_target_properties(test_native_messaging PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_native_messaging PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test
)
target_include_directories(test_native_messaging PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_native_messaging COMMAND test_native_messaging
         -o "${TEST_OUTPUT_DIR}/test_native_messaging.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_native_messaging")

# test_browser_bridge --- the MCP-side browser session state machine (id minting,
# single-winner reply matching, snapshot->ref_index, session/stale lifecycle).
# OS-agnostic (Qt Core only); links browser_bridge + browser_contract.
add_executable(test_browser_bridge
    unit/test_browser_bridge.cpp
)
set_target_properties(test_browser_bridge PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_browser_bridge PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test
)
target_include_directories(test_browser_bridge PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_browser_bridge COMMAND test_browser_bridge
         -o "${TEST_OUTPUT_DIR}/test_browser_bridge.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_browser_bridge")

# test_browser_extension_installer --- headless Chrome force-install policy + native-host
# registration. Registry tests run only on Windows (guarded in the .cpp) against a throwaway
# HKCU\Software\SAK_Test subkey; the identity guard (manifest key -> pinned id/version) runs
# everywhere. SAK_REPO_ROOT lets the identity test read the committed manifest.json.
add_executable(test_browser_extension_installer
    unit/test_browser_extension_installer.cpp
)
set_target_properties(test_browser_extension_installer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_browser_extension_installer PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_browser_extension_installer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_browser_extension_installer COMMAND test_browser_extension_installer
         -o "${TEST_OUTPUT_DIR}/test_browser_extension_installer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_browser_extension_installer")

# test_browser_bridge_security --- the load-bearing pipe security + discovery primitives
# (current-user-SID DACL + Medium NO_WRITE_UP label, per-user/session nonce pipe name,
# rendezvous record). Windows only (Win32 SID/SDDL APIs); links advapi32 via PLATFORM_LIBS.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_browser_bridge_security.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_browser_bridge_security.cpp")
endif()
    add_executable(test_browser_bridge_security
        unit/test_browser_bridge_security.cpp
    )
    set_target_properties(test_browser_bridge_security PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_browser_bridge_security PRIVATE
        sak_win32mcp
        Qt6::Core Qt6::Test ${PLATFORM_LIBS}
    )
    target_include_directories(test_browser_bridge_security PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_browser_bridge_security COMMAND test_browser_bridge_security
             -o "${TEST_OUTPUT_DIR}/test_browser_bridge_security.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(STATUS "Added unit test: test_browser_bridge_security")

# test_browser_bridge_pipe --- the bridge pipe SERVER (hardened create, accept thread,
# overlapped IO + deadline, hello/welcome handshake, peer verify) exercised end-to-end
# by an in-process client. Windows only; links the security + native-messaging codecs.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_browser_bridge_pipe.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_browser_bridge_pipe.cpp")
endif()
    add_executable(test_browser_bridge_pipe
        unit/test_browser_bridge_pipe.cpp
        support/large_allocation_counter.h
    )
    set_target_properties(test_browser_bridge_pipe PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_browser_bridge_pipe PRIVATE
        sak_win32mcp
        Qt6::Core Qt6::Test ${PLATFORM_LIBS}
    )
    target_include_directories(test_browser_bridge_pipe PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_browser_bridge_pipe COMMAND test_browser_bridge_pipe
             -o "${TEST_OUTPUT_DIR}/test_browser_bridge_pipe.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(STATUS "Added unit test: test_browser_bridge_pipe")

# test_browser_bridge_relay --- the Chrome-side RELAY (rendezvous discovery + server
# code-identity verify + hello/welcome handshake + id-transparent frame pump) and the
# MCP-side BrowserControl facade, exercised end-to-end against a real in-process pipe
# server with a fake extension. Windows only; links relay + control + transport +
# session + contract.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_browser_bridge_relay.cpp")
    message(FATAL_ERROR "Missing tracked test source: unit/test_browser_bridge_relay.cpp")
endif()
    add_executable(test_browser_bridge_relay
        unit/test_browser_bridge_relay.cpp
    )
    set_target_properties(test_browser_bridge_relay PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_browser_bridge_relay PRIVATE
        sak_win32mcp
        Qt6::Core Qt6::Test ${PLATFORM_LIBS}
    )
    target_include_directories(test_browser_bridge_relay PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_browser_bridge_relay COMMAND test_browser_bridge_relay
             -o "${TEST_OUTPUT_DIR}/test_browser_bridge_relay.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    # Forty-odd end-to-end cases over a real pipe, each waiting on attaches and quiet windows:
    # about 270 s on a loaded test PC, past the 300 s default with no margin.
    set_tests_properties(test_browser_bridge_relay PROPERTIES TIMEOUT 900)
    message(STATUS "Added unit test: test_browser_bridge_relay")

# test_browser_uploads --- which of the user's files browser_upload may send, and how each is
# cut into bridge-sized pieces that rejoin to the bytes on disk. Pure; Qt Core only.
add_executable(test_browser_uploads
    unit/test_browser_uploads.cpp
)
set_target_properties(test_browser_uploads PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_browser_uploads PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_browser_uploads PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_browser_uploads COMMAND test_browser_uploads
         -o "${TEST_OUTPUT_DIR}/test_browser_uploads.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_browser_uploads")

# test_browser_control_status --- what the panel and browser_extension_status tell a technician
# about browser control: every state, the action each offers, and the facts behind them (read
# from a throwaway HKCU key and a temp folder, never the PC's own Chrome setup).
add_executable(test_browser_control_status
    unit/test_browser_control_status.cpp
)
set_target_properties(test_browser_control_status PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_browser_control_status PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_browser_control_status PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_browser_control_status COMMAND test_browser_control_status
         -o "${TEST_OUTPUT_DIR}/test_browser_control_status.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_browser_control_status")

# test_browser_views --- the snapshot views: find, filters, scoping, region caps and the
# if_changed digest the bridge keeps per tab. Pure; Qt Core only.
add_executable(test_browser_views
    unit/test_browser_views.cpp
)
set_target_properties(test_browser_views PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_browser_views PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_browser_views PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_browser_views COMMAND test_browser_views
         -o "${TEST_OUTPUT_DIR}/test_browser_views.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_browser_views")

# test_windows_process_identity --- the image-path comparison the bridge uses to know its
# relay (and its server) is this same program, through links and 8.3 names.
add_executable(test_windows_process_identity
    unit/test_windows_process_identity.cpp
)
set_target_properties(test_windows_process_identity PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_process_identity PRIVATE
    sak_win32mcp
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_windows_process_identity PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_windows_process_identity COMMAND test_windows_process_identity
         -o "${TEST_OUTPUT_DIR}/test_windows_process_identity.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_windows_process_identity")

# test_advanced_uninstall_types - struct defaults, enums, value semantics
add_executable(test_advanced_uninstall_types
    unit/test_advanced_uninstall_types.cpp
)
set_target_properties(test_advanced_uninstall_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_uninstall_types PRIVATE
    Qt6::Core Qt6::Gui Qt6::Test
)
target_include_directories(test_advanced_uninstall_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_uninstall_types COMMAND test_advanced_uninstall_types
         -o "${TEST_OUTPUT_DIR}/test_advanced_uninstall_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_advanced_uninstall_types")

# test_windows_user_scanner --- profile/folder scanning + per-folder sizing (B10-31)
add_executable(test_windows_user_scanner
    unit/test_windows_user_scanner.cpp
)
set_target_properties(test_windows_user_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_user_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_windows_user_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_windows_user_scanner COMMAND test_windows_user_scanner
         -o "${TEST_OUTPUT_DIR}/test_windows_user_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_windows_user_scanner")

# test_app_scanner --- registry hive enumeration robustness (B10-31)
add_executable(test_app_scanner
    unit/test_app_scanner.cpp
)
set_target_properties(test_app_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_app_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_app_scanner COMMAND test_app_scanner
         -o "${TEST_OUTPUT_DIR}/test_app_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_app_scanner")

# test_chocolatey_manager --- struct defaults, parse, input validation (B10-31)
add_executable(test_chocolatey_manager
    unit/test_chocolatey_manager.cpp
)
set_target_properties(test_chocolatey_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_chocolatey_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_chocolatey_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_chocolatey_manager COMMAND test_chocolatey_manager
         -o "${TEST_OUTPUT_DIR}/test_chocolatey_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_chocolatey_manager")

# test_chocolatey_uninstall_worker --- the Uninstall button's worker: what it reports, and that it
# fails the run whenever ChocolateyManager did not uninstall (no choco.exe is ever started).
add_executable(test_chocolatey_uninstall_worker
    unit/test_chocolatey_uninstall_worker.cpp
)
set_target_properties(test_chocolatey_uninstall_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_chocolatey_uninstall_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_chocolatey_uninstall_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_chocolatey_uninstall_worker COMMAND test_chocolatey_uninstall_worker
         -o "${TEST_OUTPUT_DIR}/test_chocolatey_uninstall_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_chocolatey_uninstall_worker")

# test_leftover_shared_item_guard --- what another installed program still uses is kept, by
# Windows Installer's records, SharedDLLs and other programs' folders (fake SystemRecords).
add_executable(test_leftover_shared_item_guard
    unit/test_leftover_shared_item_guard.cpp
)
set_target_properties(test_leftover_shared_item_guard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_leftover_shared_item_guard PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_leftover_shared_item_guard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_leftover_shared_item_guard COMMAND test_leftover_shared_item_guard
         -o "${TEST_OUTPUT_DIR}/test_leftover_shared_item_guard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_leftover_shared_item_guard")

# test_install_footprint --- what an installer recorded (Windows Installer per account, Burn
# packages, Inno Setup and NSIS logs, App Paths), captured before the uninstall (fake SystemRecords).
add_executable(test_install_footprint
    unit/test_install_footprint.cpp
)
set_target_properties(test_install_footprint PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_install_footprint PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_install_footprint PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_install_footprint COMMAND test_install_footprint
         -o "${TEST_OUTPUT_DIR}/test_install_footprint.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_install_footprint")

# test_install_record_parsers --- the Inno Setup log, NSIS log and install-root readers, including
# malformed input, which must refuse (fixtures built in the test).
add_executable(test_install_record_parsers
    unit/test_install_record_parsers.cpp
)
set_target_properties(test_install_record_parsers PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_install_record_parsers PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_install_record_parsers PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_install_record_parsers COMMAND test_install_record_parsers
         -o "${TEST_OUTPUT_DIR}/test_install_record_parsers.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_install_record_parsers")

# test_uninstall_change_journal --- every cleanup change recorded first (registry export, service,
# task and firewall definitions) and an undo that is safe to run again (fake SystemRecords).
add_executable(test_uninstall_change_journal
    unit/test_uninstall_change_journal.cpp
)
set_target_properties(test_uninstall_change_journal PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_uninstall_change_journal PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_uninstall_change_journal PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_uninstall_change_journal COMMAND test_uninstall_change_journal
         -o "${TEST_OUTPUT_DIR}/test_uninstall_change_journal.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_uninstall_change_journal")

# test_windows_integration_scan --- what ties a program into Windows, found by what each entry
# points at (services by ImagePath, task XML, COM, protocols, shell extensions, firewall, fonts,
# ODBC, Run values, .lnk targets), from a fake SystemRecords.
add_executable(test_windows_integration_scan
    unit/test_windows_integration_scan.cpp
)
set_target_properties(test_windows_integration_scan PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_integration_scan PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_windows_integration_scan PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_windows_integration_scan COMMAND test_windows_integration_scan
         -o "${TEST_OUTPUT_DIR}/test_windows_integration_scan.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_windows_integration_scan")

# test_user_accounts --- the signed-in person is explorer.exe's owner, not the elevated account;
# other accounts are read only through hives Windows already has loaded (fake SystemRecords).
add_executable(test_user_accounts
    unit/test_user_accounts.cpp
)
set_target_properties(test_user_accounts PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_user_accounts PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_user_accounts PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_user_accounts COMMAND test_user_accounts
         -o "${TEST_OUTPUT_DIR}/test_user_accounts.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_user_accounts")

# test_hive_lease --- a hive S.A.K. loads is lease-named, read by its account's SID while held,
# always unloaded; the sweep unloads only what a crashed run left (fake loader).
add_executable(test_hive_lease
    unit/test_hive_lease.cpp
)
set_target_properties(test_hive_lease PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_hive_lease PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_hive_lease PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_hive_lease COMMAND test_hive_lease
         -o "${TEST_OUTPUT_DIR}/test_hive_lease.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_hive_lease")

# test_offline_windows --- an offline Windows is inventoried from copies of its hives, from NTFS only,
# never written; the copies are unloaded and deleted (fake host).
add_executable(test_offline_windows
    unit/test_offline_windows.cpp
)
set_target_properties(test_offline_windows PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_offline_windows PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_offline_windows PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_offline_windows COMMAND test_offline_windows
         -o "${TEST_OUTPUT_DIR}/test_offline_windows.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_offline_windows")

# test_chocolatey_layout --- what Chocolatey installs lives in data\chocolatey, never among the
# program files the elevation check verifies; legacy state moves out, a planted program does not.
add_executable(test_chocolatey_layout
    unit/test_chocolatey_layout.cpp
)
set_target_properties(test_chocolatey_layout PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_chocolatey_layout PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_chocolatey_layout PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_chocolatey_layout COMMAND test_chocolatey_layout
         -o "${TEST_OUTPUT_DIR}/test_chocolatey_layout.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_chocolatey_layout")

# test_cleanup_worker --- construction, enum coverage, recycle-fallback surfacing (B10-23)
add_executable(test_cleanup_worker
    unit/test_cleanup_worker.cpp
)
set_target_properties(test_cleanup_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_cleanup_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_cleanup_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_cleanup_worker COMMAND test_cleanup_worker
         -o "${TEST_OUTPUT_DIR}/test_cleanup_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_cleanup_worker")

# test_advanced_uninstall_controller - state machine, queue, settings, input validation
add_executable(test_advanced_uninstall_controller
    unit/test_advanced_uninstall_controller.cpp
)
set_target_properties(test_advanced_uninstall_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_advanced_uninstall_controller PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_advanced_uninstall_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_advanced_uninstall_controller COMMAND test_advanced_uninstall_controller
         -o "${TEST_OUTPUT_DIR}/test_advanced_uninstall_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_advanced_uninstall_controller")

# Source-inspection tests read committed source through the configured source root.
# Executable-relative ../.. breaks in nested build trees and can silently read build/src.
foreach(_sak_source_root_test IN ITEMS
        test_partition_manager_panel
        test_process_runner
        test_uup_dump_api
        test_cleanup_worker
        test_advanced_uninstall_controller
        test_browser_extension_installer
        test_windows_usb_creator)
    target_compile_definitions(${_sak_source_root_test} PRIVATE
        SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
endforeach()

# test_leftover_scanner - pattern building, risk classification, scan levels, cancellation
add_executable(test_leftover_scanner
    unit/test_leftover_scanner.cpp
)
set_target_properties(test_leftover_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_leftover_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_leftover_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_leftover_scanner COMMAND test_leftover_scanner
         -o "${TEST_OUTPUT_DIR}/test_leftover_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_leftover_scanner")

# test_program_enumerator --- enumeration signals (generation token), bloatware/orphan detection
add_executable(test_program_enumerator
    unit/test_program_enumerator.cpp
)
set_target_properties(test_program_enumerator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_program_enumerator PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_program_enumerator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_program_enumerator COMMAND test_program_enumerator
         -o "${TEST_OUTPUT_DIR}/test_program_enumerator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_program_enumerator")

# test_registry_snapshot_engine - diff logic, pattern matching, capture smoke test
add_executable(test_registry_snapshot_engine
    unit/test_registry_snapshot_engine.cpp
)
set_target_properties(test_registry_snapshot_engine PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_registry_snapshot_engine PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_registry_snapshot_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_registry_snapshot_engine COMMAND test_registry_snapshot_engine
         -o "${TEST_OUTPUT_DIR}/test_registry_snapshot_engine.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_registry_snapshot_engine")

# ============================================================================
# Network Diagnostic Panel Tests
# ============================================================================

# test_network_diagnostic_types - value/move semantics, enums, compile-time invariants
add_executable(test_network_diagnostic_types
    unit/test_network_diagnostic_types.cpp
)
set_target_properties(test_network_diagnostic_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_diagnostic_types PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_network_diagnostic_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_diagnostic_types COMMAND test_network_diagnostic_types
         -o "${TEST_OUTPUT_DIR}/test_network_diagnostic_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_diagnostic_types")

# test_network_diagnostic_utils - WiFi freq conversion, vendor lookup, port presets, DNS lists
add_executable(test_network_diagnostic_utils
    unit/test_network_diagnostic_utils.cpp
)
set_target_properties(test_network_diagnostic_utils PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_diagnostic_utils PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_network_diagnostic_utils PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_diagnostic_utils COMMAND test_network_diagnostic_utils
         -o "${TEST_OUTPUT_DIR}/test_network_diagnostic_utils.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_diagnostic_utils")

# test_network_share_browser -- SMB share discovery: value shape plus the fail-closed split
# between an authoritative discoveryComplete and a partial/failed discoveryFailed.
add_executable(test_network_share_browser
    unit/test_network_share_browser.cpp
)
set_target_properties(test_network_share_browser PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_share_browser PRIVATE
    sak_core
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_network_share_browser PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_share_browser COMMAND test_network_share_browser
         -o "${TEST_OUTPUT_DIR}/test_network_share_browser.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_share_browser")

# ============================================================================
# Previously unwired unit tests
#
# The suites below existed under unit/ and were listed in tests/README.md, but
# had no target in this file, so they never built and never ran. They are wired
# with the same per-target idiom as the rest of the file. Grouped here (rather
# than scattered by subject) so the set stays auditable: a test file with no
# target is invisible, and this block is the record of the ones that were.
# ============================================================================

# test_active_connections_monitor -- MonitorConfig/ConnectionInfo defaults, start/stop
# lifecycle, and the live TCP/UDP table snapshot (iphlpapi, no network traffic).
add_executable(test_active_connections_monitor
    unit/test_active_connections_monitor.cpp
)
set_target_properties(test_active_connections_monitor PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_active_connections_monitor PRIVATE
    sak_core
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_active_connections_monitor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_active_connections_monitor COMMAND test_active_connections_monitor
         -o "${TEST_OUTPUT_DIR}/test_active_connections_monitor.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_active_connections_monitor")

# test_bundled_tools_manager -- singleton identity, bundled tool/script/module path
# composition, and existence probes for absent entries.
add_executable(test_bundled_tools_manager
    unit/test_bundled_tools_manager.cpp
)
set_target_properties(test_bundled_tools_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_bundled_tools_manager PRIVATE
    sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_bundled_tools_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_bundled_tools_manager COMMAND test_bundled_tools_manager
         -o "${TEST_OUTPUT_DIR}/test_bundled_tools_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_bundled_tools_manager")

# test_drive_unmounter -- construction, error channel, and the read-only volume query
# for a physical drive number that cannot exist (no unmount is ever attempted).
add_executable(test_drive_unmounter
    unit/test_drive_unmounter.cpp
)
set_target_properties(test_drive_unmounter PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_drive_unmounter PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_drive_unmounter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_drive_unmounter COMMAND test_drive_unmounter
         -o "${TEST_OUTPUT_DIR}/test_drive_unmounter.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_drive_unmounter")

# test_image_source -- ImageMetadata validity, extension format detection, and the
# DecompressorFactory-backed isCompressed classification (streamable vs not).
add_executable(test_image_source
    unit/test_image_source.cpp
)
set_target_properties(test_image_source PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_image_source PRIVATE
    sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Test ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA ${PLATFORM_LIBS}
)
target_include_directories(test_image_source PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_image_source COMMAND test_image_source
         -o "${TEST_OUTPUT_DIR}/test_image_source.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_image_source")

# test_network_adapter_inspector -- the pure formatting seams (link speed, MAC bytes),
# which are the parts that need no adapter present.
add_executable(test_network_adapter_inspector
    unit/test_network_adapter_inspector.cpp
)
set_target_properties(test_network_adapter_inspector PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_adapter_inspector PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_network_adapter_inspector PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_adapter_inspector COMMAND test_network_adapter_inspector
         -o "${TEST_OUTPUT_DIR}/test_network_adapter_inspector.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_adapter_inspector")

# test_network_diagnostic_controller -- idle state, operation bookkeeping, and the
# fail-closed input guards (unknown report format, out-of-range LAN transfer bounds).
# Links the whole tool set the controller owns; none of the tests start a tool.
add_executable(test_network_diagnostic_controller
    unit/test_network_diagnostic_controller.cpp
    support/tcp_listeners.h
)
set_target_properties(test_network_diagnostic_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_diagnostic_controller PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_network_diagnostic_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_diagnostic_controller COMMAND test_network_diagnostic_controller
         -o "${TEST_OUTPUT_DIR}/test_network_diagnostic_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_diagnostic_controller")

# test_port_scanner -- well-known service naming, the scan presets, and ScanConfig
# defaults. No socket is opened by any of these.
add_executable(test_port_scanner
    unit/test_port_scanner.cpp
)
set_target_properties(test_port_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_port_scanner PRIVATE
    sak_core
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_port_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_port_scanner COMMAND test_port_scanner
         -o "${TEST_OUTPUT_DIR}/test_port_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_port_scanner")

# test_uninstall_worker -- construction, report/value defaults, enum ordering, and the
# native-uninstall exit-code classifier (3010 reboot-required is a success).
add_executable(test_uninstall_worker
    unit/test_uninstall_worker.cpp
)
set_target_properties(test_uninstall_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
# Qt6::Gui is REQUIRED, not incidental: advanced_uninstall_types.h includes <QImage> for the
# program icon, so ProgramInfo cannot compile without it. Mirrors test_advanced_uninstall_-
# controller, which links the same sources. QGuiApplication opens no window here.
target_link_libraries(test_uninstall_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_uninstall_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_uninstall_worker COMMAND test_uninstall_worker
         -o "${TEST_OUTPUT_DIR}/test_uninstall_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_uninstall_worker")

# test_wifi_analyzer -- freq/channel/band helpers, channel utilization, and the
# B9-13 per-BSSID security seam (deriveBssSecurity: RSN/WPA IE + Privacy bit).
add_executable(test_wifi_analyzer
    unit/test_wifi_analyzer.cpp
)
set_target_properties(test_wifi_analyzer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_wifi_analyzer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_wifi_analyzer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_wifi_analyzer COMMAND test_wifi_analyzer
         -o "${TEST_OUTPUT_DIR}/test_wifi_analyzer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_wifi_analyzer")

# test_bandwidth_tester -- iPerf config, server lifecycle guards, and the B9-16
# per-instance firewall-rule-name seam (composeFirewallRuleName uniqueness).
add_executable(test_bandwidth_tester
    unit/test_bandwidth_tester.cpp
    support/tcp_listeners.h
)
set_target_properties(test_bandwidth_tester PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_bandwidth_tester PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_bandwidth_tester PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_bandwidth_tester COMMAND test_bandwidth_tester
         -o "${TEST_OUTPUT_DIR}/test_bandwidth_tester.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_bandwidth_tester")

# test_connectivity_tester -- ping/traceroute/MTR config structs, a live localhost
# ping, and the B9-17 sanitizeConfig bounds seams (clamp count/ttl/packet/etc.).
add_executable(test_connectivity_tester
    unit/test_connectivity_tester.cpp
)
set_target_properties(test_connectivity_tester PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_connectivity_tester PRIVATE
    sak_core
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_connectivity_tester PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_connectivity_tester COMMAND test_connectivity_tester
         -o "${TEST_OUTPUT_DIR}/test_connectivity_tester.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_connectivity_tester")

# test_dns_diagnostic_tool -- well-known servers, supported record types, and the
# B9-18 seams (record-type validation, numeric-IPv4 guard, order-insensitive compare).
add_executable(test_dns_diagnostic_tool
    unit/test_dns_diagnostic_tool.cpp
)
set_target_properties(test_dns_diagnostic_tool PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_dns_diagnostic_tool PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_dns_diagnostic_tool PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_dns_diagnostic_tool COMMAND test_dns_diagnostic_tool
         -o "${TEST_OUTPUT_DIR}/test_dns_diagnostic_tool.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_dns_diagnostic_tool")

# test_network_diagnostic_report - HTML/JSON report generation, sections, metadata
add_executable(test_network_diagnostic_report
    unit/test_network_diagnostic_report.cpp
    support/junction_fixture.h
)
set_target_properties(test_network_diagnostic_report PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_diagnostic_report PRIVATE
    sak_core
    Qt6::Core Qt6::Test
)
target_include_directories(test_network_diagnostic_report PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_diagnostic_report COMMAND test_network_diagnostic_report
         -o "${TEST_OUTPUT_DIR}/test_network_diagnostic_report.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_diagnostic_report")

# ============================================================================
# Unit Tests - Utility & Deduplication
# ============================================================================

# test_format_utils - sak::formatBytes() display formatting
add_executable(test_format_utils
    unit/test_format_utils.cpp
)
set_target_properties(test_format_utils PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_format_utils PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_format_utils PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_format_utils COMMAND test_format_utils
         -o "${TEST_OUTPUT_DIR}/test_format_utils.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_format_utils")

# test_wifi_profile_scanner - WiFi profile name/security parsing
# test_csv_escape --- the single CSV cell writer. Four writers existed and two of them carried no
# formula guard, on paths that export externally-sourced text (advisory feeds, WiFi SSIDs).
# Header-only and pure, so this needs no production source.
add_executable(test_csv_escape
    unit/test_csv_escape.cpp
    ../include/sak/csv_escape.h
)
set_target_properties(test_csv_escape PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_csv_escape PRIVATE
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_csv_escape PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_csv_escape COMMAND test_csv_escape
         -o "${TEST_OUTPUT_DIR}/test_csv_escape.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_csv_escape")

# test_windows_path_policy --- the shared screening dialect in windows_path_policy.h. It gates two
# real authorities and had NO direct unit test: literalLocalPathTrusted screens a registry string
# any user can write under HKCU before the uninstaller launches it ELEVATED or deletes a directory
# RECURSIVELY, and isSafeChildName screens a name about to become a file or folder in a chosen
# directory. Header-only and pure, so this needs no production source.
add_executable(test_windows_path_policy
    unit/test_windows_path_policy.cpp
    ../include/sak/windows_path_policy.h
)
set_target_properties(test_windows_path_policy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_windows_path_policy PRIVATE
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_windows_path_policy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_windows_path_policy COMMAND test_windows_path_policy
         -o "${TEST_OUTPUT_DIR}/test_windows_path_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_windows_path_policy")

# test_network_adapter_admin --- the pure half of enable/disable/rename (R5-IDX-19c):
# new-name validation, resolution against the system's own adapter list, and the exact netsh
# argument vectors. No adapter is touched, so this runs anywhere.
add_executable(test_network_adapter_admin
    unit/test_network_adapter_admin.cpp
)
set_target_properties(test_network_adapter_admin PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_adapter_admin PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_network_adapter_admin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_network_adapter_admin COMMAND test_network_adapter_admin
         -o "${TEST_OUTPUT_DIR}/test_network_adapter_admin.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_adapter_admin")

# test_network_reset_safeguard -- Reset Network's record of every adapter, its reading of netsh's
# answer and its put-back plan, against output captured on a stock Windows 11 26200 VM (fix round S)
add_executable(test_network_reset_safeguard
    unit/test_network_reset_safeguard.cpp
    support/junction_fixture.h
)
set_target_properties(test_network_reset_safeguard PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_network_reset_safeguard PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_network_reset_safeguard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
target_compile_definitions(test_network_reset_safeguard PRIVATE
    SAK_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
add_test(NAME test_network_reset_safeguard COMMAND test_network_reset_safeguard
         -o "${TEST_OUTPUT_DIR}/test_network_reset_safeguard.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_network_reset_safeguard")

add_executable(test_wifi_profile_scanner
    unit/test_wifi_profile_scanner.cpp
)
set_target_properties(test_wifi_profile_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_wifi_profile_scanner PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_wifi_profile_scanner PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_wifi_profile_scanner COMMAND test_wifi_profile_scanner
         -o "${TEST_OUTPUT_DIR}/test_wifi_profile_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_wifi_profile_scanner")

# ============================================================================
# Unit Tests - Email & PST/OST Inspector Panel
# ============================================================================

# test_email_types - struct defaults, enum values, constants validation
add_executable(test_email_types
    unit/test_email_types.cpp
)
set_target_properties(test_email_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_types PRIVATE
    Qt6::Core Qt6::Test
)
target_include_directories(test_email_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_types COMMAND test_email_types
         -o "${TEST_OUTPUT_DIR}/test_email_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_types")

# test_pst_parser - header validation, magic, encryption, lifecycle
add_executable(test_pst_parser
    unit/test_pst_parser.cpp
)
set_target_properties(test_pst_parser PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_pst_parser PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_pst_parser PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_pst_parser COMMAND test_pst_parser
         -o "${TEST_OUTPUT_DIR}/test_pst_parser.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_pst_parser")

# test_pst_store_structure - whole generated stores: the shapes real Outlook files have
add_executable(test_pst_store_structure
    unit/test_pst_store_structure.cpp
    support/pst_store_builder.h
)
set_target_properties(test_pst_store_structure PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_pst_store_structure PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_pst_store_structure PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_pst_store_structure COMMAND test_pst_store_structure
         -o "${TEST_OUTPUT_DIR}/test_pst_store_structure.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_pst_store_structure")

# test_pst_recurrence - repeating appointments: the pattern, the zone, and failing clearly
add_executable(test_pst_recurrence
    unit/test_pst_recurrence.cpp
    support/recurrence_blob.h
)
set_target_properties(test_pst_recurrence PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_pst_recurrence PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_pst_recurrence PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_pst_recurrence COMMAND test_pst_recurrence
         -o "${TEST_OUTPUT_DIR}/test_pst_recurrence.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_pst_recurrence")

# test_email_ics_writer - what an exported calendar says, in RFC 5545
add_executable(test_email_ics_writer
    unit/test_email_ics_writer.cpp
    support/recurrence_blob.h
)
set_target_properties(test_email_ics_writer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_ics_writer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_ics_writer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_ics_writer COMMAND test_email_ics_writer
         -o "${TEST_OUTPUT_DIR}/test_email_ics_writer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_ics_writer")

# test_mbox_python_reader - a converted mailbox read by Python's mailbox module. Python itself is
# found further down this file, so the paths it needs are set there.
add_executable(test_mbox_python_reader
    unit/test_mbox_python_reader.cpp
    support/pst_store_builder.h
)
set_target_properties(test_mbox_python_reader PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_mbox_python_reader PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_mbox_python_reader PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_mbox_python_reader COMMAND test_mbox_python_reader
         -o "${TEST_OUTPUT_DIR}/test_mbox_python_reader.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_mbox_python_reader")

# test_pst_rtf_body - compressed RTF bodies: MS-OXRTFCP vectors and text extraction
add_executable(test_pst_rtf_body
    unit/test_pst_rtf_body.cpp
)
set_target_properties(test_pst_rtf_body PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_pst_rtf_body PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_pst_rtf_body PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_pst_rtf_body COMMAND test_pst_rtf_body
         -o "${TEST_OUTPUT_DIR}/test_pst_rtf_body.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_pst_rtf_body")

# test_ost_conversion_scope - what a store-to-MBOX conversion covers, on whole generated stores
add_executable(test_ost_conversion_scope
    unit/test_ost_conversion_scope.cpp
    support/pst_store_builder.h
)
set_target_properties(test_ost_conversion_scope PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ost_conversion_scope PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ost_conversion_scope PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ost_conversion_scope COMMAND test_ost_conversion_scope
         -o "${TEST_OUTPUT_DIR}/test_ost_conversion_scope.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ost_conversion_scope")

# test_ost_converter_widget - the converter tab: queue row outcomes and the options it hands on
add_executable(test_ost_converter_widget
    unit/test_ost_converter_widget.cpp
    ../resources/icons.qrc
)
set_target_properties(test_ost_converter_widget PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ost_converter_widget PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ost_converter_widget PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ost_converter_widget COMMAND test_ost_converter_widget
         -o "${TEST_OUTPUT_DIR}/test_ost_converter_widget.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform.
set_tests_properties(test_ost_converter_widget PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_ost_converter_widget")

# test_email_tools_mailbox_views - the Inspector's views over a real controller and generated stores
add_executable(test_email_tools_mailbox_views
    unit/test_email_tools_mailbox_views.cpp
    support/junction_fixture.h
    support/pst_store_builder.h
    ../resources/icons.qrc
)
set_target_properties(test_email_tools_mailbox_views PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_tools_mailbox_views PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_tools_mailbox_views PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_tools_mailbox_views COMMAND test_email_tools_mailbox_views
         -o "${TEST_OUTPUT_DIR}/test_email_tools_mailbox_views.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform.
set_tests_properties(test_email_tools_mailbox_views PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_email_tools_mailbox_views")

# test_vulnerability_panel - what the scan outcome says on screen
add_executable(test_vulnerability_panel
    unit/test_vulnerability_panel.cpp
    support/junction_fixture.h
    ../resources/icons.qrc
)
set_target_properties(test_vulnerability_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_vulnerability_panel PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_vulnerability_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_vulnerability_panel COMMAND test_vulnerability_panel
         -o "${TEST_OUTPUT_DIR}/test_vulnerability_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform.
set_tests_properties(test_vulnerability_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_vulnerability_panel")

# test_harbor_lane_sample - the fictional mailbox the wiki's screenshots open, proved openable
add_executable(test_harbor_lane_sample
    unit/test_harbor_lane_sample.cpp
    support/harbor_lane_sample.h
    support/pst_store_builder.h
)
set_target_properties(test_harbor_lane_sample PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_harbor_lane_sample PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_harbor_lane_sample PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_harbor_lane_sample COMMAND test_harbor_lane_sample
         -o "${TEST_OUTPUT_DIR}/test_harbor_lane_sample.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# Draws the sample's pictures, so it needs a platform plugin, not a display.
set_tests_properties(test_harbor_lane_sample PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_harbor_lane_sample")

# make_sample_pst - writes harbor-lane-sample.pst for the wiki's screenshot capture
add_executable(make_sample_pst
    tools/make_sample_pst.cpp
    support/harbor_lane_sample.h
    support/pst_store_builder.h
)
set_target_properties(make_sample_pst PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(make_sample_pst PRIVATE Qt6::Core Qt6::Gui ${PLATFORM_LIBS})
target_include_directories(make_sample_pst PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
# Run so the generator cannot rot: it must still write a file on every build of the tests.
add_test(NAME make_sample_pst
         COMMAND make_sample_pst "${TEST_OUTPUT_DIR}/harbor-lane-sample.pst" 2026-11
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(make_sample_pst PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# test_ost_integration - opens generated OST/PST fixtures through full parse/export pipeline
add_executable(test_ost_integration
    integration/test_ost_integration.cpp
)
set_target_properties(test_ost_integration PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ost_integration PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ost_integration PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ost_integration COMMAND test_ost_integration
         -o "${TEST_OUTPUT_DIR}/test_ost_integration.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added integration test: test_ost_integration")

# test_mbox_parser - indexing, message loading, From line detection
add_executable(test_mbox_parser
    unit/test_mbox_parser.cpp
)
set_target_properties(test_mbox_parser PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_mbox_parser PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_mbox_parser PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_mbox_parser COMMAND test_mbox_parser
         -o "${TEST_OUTPUT_DIR}/test_mbox_parser.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_mbox_parser")

# test_email_inspector_panel - search scope, the fields searched, and hits reaching the item list
add_executable(test_email_inspector_panel
    unit/test_email_inspector_panel.cpp
    support/pst_fixture.h
    ../resources/icons.qrc
)
set_target_properties(test_email_inspector_panel PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_inspector_panel PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_inspector_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_inspector_panel COMMAND test_email_inspector_panel
         -o "${TEST_OUTPUT_DIR}/test_email_inspector_panel.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# GUI suite on the offscreen platform; the cases answer their own dialogs.
set_tests_properties(test_email_inspector_panel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_email_inspector_panel")

# test_email_safe_text_browser - the data:-only resource rule every in-process mail view applies
# through loadResource(), and the browser refusing a local file. Offscreen.
add_executable(test_email_safe_text_browser
    unit/test_email_safe_text_browser.cpp
    ../include/sak/email_safe_text_browser.h
)
set_target_properties(test_email_safe_text_browser PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_safe_text_browser PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
)
target_include_directories(test_email_safe_text_browser PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_safe_text_browser COMMAND test_email_safe_text_browser
         -o "${TEST_OUTPUT_DIR}/test_email_safe_text_browser.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
set_tests_properties(test_email_safe_text_browser PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_email_safe_text_browser")

# test_email_remote_image_fetch - the Images switch fetch: public addresses only, pinned, capped, timed
add_executable(test_email_remote_image_fetch
    unit/test_email_remote_image_fetch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/gui/email_remote_image_fetch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../include/sak/email_remote_image_fetch.h
)
set_target_properties(test_email_remote_image_fetch PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_remote_image_fetch PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
    Qt6::Network Qt6::Concurrent ncrypt crypt32
)
target_include_directories(test_email_remote_image_fetch PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_remote_image_fetch COMMAND test_email_remote_image_fetch
         -o "${TEST_OUTPUT_DIR}/test_email_remote_image_fetch.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
target_compile_definitions(test_email_remote_image_fetch PRIVATE SAK_CORE_TEST_HOOKS)
set_tests_properties(test_email_remote_image_fetch PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
message(STATUS "Added unit test: test_email_remote_image_fetch")
set_tests_properties(test_email_remote_image_fetch PROPERTIES TIMEOUT 600
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=120000")

# test_email_preview_content - what the email preview hands the UNTRUSTED web view and its text pane
add_executable(test_email_preview_content
    unit/test_email_preview_content.cpp
)
set_target_properties(test_email_preview_content PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_preview_content PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_preview_content PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_preview_content COMMAND test_email_preview_content
         -o "${TEST_OUTPUT_DIR}/test_email_preview_content.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_preview_content")

# test_email_link_policy - a link clicked in an email: which kinds are offered and how they are shown
add_executable(test_email_link_policy
    unit/test_email_link_policy.cpp
)
set_target_properties(test_email_link_policy PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_link_policy PRIVATE
    sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_link_policy PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_link_policy COMMAND test_email_link_policy
         -o "${TEST_OUTPUT_DIR}/test_email_link_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_link_policy")

# test_email_search_worker - criteria, cancel, search hit structure
add_executable(test_email_search_worker
    unit/test_email_search_worker.cpp
)
set_target_properties(test_email_search_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_search_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_search_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_search_worker COMMAND test_email_search_worker
         -o "${TEST_OUTPUT_DIR}/test_email_search_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_search_worker")

# test_email_export_worker - config, result, format coverage
add_executable(test_email_export_worker
    unit/test_email_export_worker.cpp
    support/pst_store_builder.h
    support/junction_fixture.h
)
set_target_properties(test_email_export_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_export_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_export_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_export_worker COMMAND test_email_export_worker
         -o "${TEST_OUTPUT_DIR}/test_email_export_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_export_worker")

# test_email_profile_manager - discovery, backup/restore, linked files
add_executable(test_email_profile_manager
    unit/test_email_profile_manager.cpp
)
set_target_properties(test_email_profile_manager PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_profile_manager PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_profile_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_profile_manager COMMAND test_email_profile_manager
         -o "${TEST_OUTPUT_DIR}/test_email_profile_manager.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_profile_manager")

# test_wifi_setup_script --- injection-safe WLAN .cmd builder
add_executable(test_wifi_setup_script
    unit/test_wifi_setup_script.cpp
)
set_target_properties(test_wifi_setup_script PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_wifi_setup_script PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_wifi_setup_script PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_wifi_setup_script COMMAND test_wifi_setup_script
         -o "${TEST_OUTPUT_DIR}/test_wifi_setup_script.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_wifi_setup_script")

# test_deadline_canceller --- header-only deadline/cancel monitor (single-winner finish/timeout race)
add_executable(test_deadline_canceller
    unit/test_deadline_canceller.cpp
    ../include/sak/deadline_canceller.h
)
set_target_properties(test_deadline_canceller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_deadline_canceller PRIVATE
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_deadline_canceller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_deadline_canceller COMMAND test_deadline_canceller
         -o "${TEST_OUTPUT_DIR}/test_deadline_canceller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_deadline_canceller")

# test_email_attachment_saver --- short-write + dedupe integrity
add_executable(test_email_attachment_saver
    unit/test_email_attachment_saver.cpp
    support/junction_fixture.h
)
set_target_properties(test_email_attachment_saver PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_attachment_saver PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_attachment_saver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_attachment_saver COMMAND test_email_attachment_saver
         -o "${TEST_OUTPUT_DIR}/test_email_attachment_saver.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_attachment_saver")

# test_email_attachments_browser_dialog --- exact folder/item failure correlation and save errors
add_executable(test_email_attachments_browser_dialog
    unit/test_email_attachments_browser_dialog.cpp
)
set_target_properties(test_email_attachments_browser_dialog PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_attachments_browser_dialog PRIVATE
    sak_gui sak_core sak_foundation
    Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_attachments_browser_dialog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_attachments_browser_dialog COMMAND test_email_attachments_browser_dialog
         -o "${TEST_OUTPUT_DIR}/test_email_attachments_browser_dialog.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_attachments_browser_dialog")

# test_email_view_ids --- fail-closed decoding of view-item folder/message ids
add_executable(test_email_view_ids
    unit/test_email_view_ids.cpp
    ../include/sak/email_view_ids.h
)
set_target_properties(test_email_view_ids PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_view_ids PRIVATE
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_view_ids PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_view_ids COMMAND test_email_view_ids
         -o "${TEST_OUTPUT_DIR}/test_email_view_ids.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_view_ids")

# test_email_report_generator - HTML, JSON, CSV output validation
add_executable(test_email_report_generator
    unit/test_email_report_generator.cpp
)
set_target_properties(test_email_report_generator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_report_generator PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_report_generator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_report_generator COMMAND test_email_report_generator
         -o "${TEST_OUTPUT_DIR}/test_email_report_generator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_report_generator")

# test_package_internalization_engine -- B10-11 pure isSafePackageComponent seam
# (package id / version cannot escape the work dir), and .nupkg extract/repack through the
# app's zip engine (QZipWriter builds the hostile fixtures). No network at runtime.
add_executable(test_package_internalization_engine
    unit/test_package_internalization_engine.cpp
    support/junction_fixture.h
    support/large_allocation_counter.h
    support/loopback_http_server.h
)
set_target_properties(test_package_internalization_engine PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_package_internalization_engine PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::CorePrivate Qt6::Network Qt6::Xml Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_package_internalization_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_package_internalization_engine
         COMMAND test_package_internalization_engine
         -o "${TEST_OUTPUT_DIR}/test_package_internalization_engine.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_package_internalization_engine")

# test_offline_deployment_worker --- pure path-safety seams (B10-12/13/14)
add_executable(test_offline_deployment_worker
    unit/test_offline_deployment_worker.cpp
    support/junction_fixture.h
)
set_target_properties(test_offline_deployment_worker PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_offline_deployment_worker PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network Qt6::Xml Qt6::Concurrent ${PLATFORM_LIBS}
)
target_include_directories(test_offline_deployment_worker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_offline_deployment_worker
         COMMAND test_offline_deployment_worker
         -o "${TEST_OUTPUT_DIR}/test_offline_deployment_worker.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_offline_deployment_worker")

# test_offline_package_builder - builds the Office PC offline deployment bundle
add_executable(test_offline_package_builder
    integration/test_offline_package_builder.cpp
)
set_target_properties(test_offline_package_builder PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_offline_package_builder PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test Qt6::Network Qt6::Xml Qt6::Concurrent ${PLATFORM_LIBS}
)
target_include_directories(test_offline_package_builder PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_offline_package_builder
         COMMAND test_offline_package_builder
         -o "${TEST_OUTPUT_DIR}/test_offline_package_builder.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
# This integration test intentionally downloads and repacks real package
# assets, so the default 300s CTest timeout creates false failures when
# upstream package/CDN latency spikes.
set_tests_properties(test_offline_package_builder PROPERTIES TIMEOUT 900)
message(STATUS "Added integration test: test_offline_package_builder")

# test_ost_converter_types - type defaults, constants, enum coverage
add_executable(test_ost_converter_types
    unit/test_ost_converter_types.cpp
    ../include/sak/ost_converter_types.h
    ../include/sak/ost_converter_constants.h
)
set_target_properties(test_ost_converter_types PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ost_converter_types PRIVATE
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ost_converter_types PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ost_converter_types COMMAND test_ost_converter_types
         -o "${TEST_OUTPUT_DIR}/test_ost_converter_types.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ost_converter_types")

# test_email_folder_selection - which folders are MAIL folders, shared by the Email
# Inspector tree and its "Export ALL Mail Folders" whole-store export.
add_executable(test_email_folder_selection
    unit/test_email_folder_selection.cpp
)
set_target_properties(test_email_folder_selection PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_email_folder_selection PRIVATE
    sak_core
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_email_folder_selection PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_email_folder_selection COMMAND test_email_folder_selection
         -o "${TEST_OUTPUT_DIR}/test_email_folder_selection.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_email_folder_selection")

# test_eml_writer - RFC 5322 output, filename sanitization, collision handling
add_executable(test_eml_writer
    unit/test_eml_writer.cpp
    ../include/sak/email_types.h
    support/junction_fixture.h
)
set_target_properties(test_eml_writer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_eml_writer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_eml_writer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_eml_writer COMMAND test_eml_writer
         -o "${TEST_OUTPUT_DIR}/test_eml_writer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_eml_writer")

# test_ost_converter_controller - queue management, duplicate detection
add_executable(test_ost_converter_controller
    unit/test_ost_converter_controller.cpp
)
set_target_properties(test_ost_converter_controller PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_ost_converter_controller PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_ost_converter_controller PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_ost_converter_controller COMMAND test_ost_converter_controller
         -o "${TEST_OUTPUT_DIR}/test_ost_converter_controller.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_ost_converter_controller")

# test_mbox_writer - Unix mbox format, From_ escaping, per-folder
add_executable(test_mbox_writer
    unit/test_mbox_writer.cpp
    ../include/sak/email_types.h
)
set_target_properties(test_mbox_writer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_mbox_writer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_mbox_writer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_mbox_writer COMMAND test_mbox_writer
         -o "${TEST_OUTPUT_DIR}/test_mbox_writer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_mbox_writer")

# test_html_email_writer - styled HTML output, data URIs
add_executable(test_html_email_writer
    unit/test_html_email_writer.cpp
    ../include/sak/email_types.h
    support/junction_fixture.h
)
set_target_properties(test_html_email_writer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_html_email_writer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_html_email_writer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_html_email_writer COMMAND test_html_email_writer
         -o "${TEST_OUTPUT_DIR}/test_html_email_writer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_html_email_writer")

# test_pdf_email_writer - QPdfWriter output, PDF header
add_executable(test_pdf_email_writer
    unit/test_pdf_email_writer.cpp
    ../include/sak/email_types.h
    support/junction_fixture.h
)
set_target_properties(test_pdf_email_writer PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_pdf_email_writer PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_pdf_email_writer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_pdf_email_writer COMMAND test_pdf_email_writer
         -o "${TEST_OUTPUT_DIR}/test_pdf_email_writer.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_pdf_email_writer")

# test_conversion_report_generator - HTML report, CSV manifest
add_executable(test_conversion_report_generator
    unit/test_conversion_report_generator.cpp
    support/junction_fixture.h
    ../include/sak/ost_converter_types.h
    ../include/sak/email_types.h
)
set_target_properties(test_conversion_report_generator PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_conversion_report_generator PRIVATE
    sak_core sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
target_include_directories(test_conversion_report_generator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
)
add_test(NAME test_conversion_report_generator COMMAND test_conversion_report_generator
         -o "${TEST_OUTPUT_DIR}/test_conversion_report_generator.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
message(STATUS "Added unit test: test_conversion_report_generator")

# ============================================================================
# Test Targets
# ============================================================================

# Run all tests
add_custom_target(run_all_tests
    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure --verbose
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Running all tests..."
)

# Run unit tests only
add_custom_target(run_unit_tests
    COMMAND ${CMAKE_CTEST_COMMAND} -R "^test_" -E "_workflow|_pipeline" --output-on-failure
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Running unit tests..."
)

# Run integration tests only
add_custom_target(run_integration_tests
    COMMAND ${CMAKE_CTEST_COMMAND} -R "test_(backup|migration)_workflow|test_uup_conversion_pipeline|test_ost_integration|test_offline_package_builder" --output-on-failure
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Running integration tests..."
)

# Generate test report
add_custom_target(test_report
    COMMAND ${CMAKE_CTEST_COMMAND} --output-junit "${TEST_OUTPUT_DIR}/test_results.xml"
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Generating test report..."
)

message(STATUS "")
message(STATUS "Test Targets:")
message(STATUS "  run_all_tests - Run all unit and integration tests")
message(STATUS "  run_unit_tests - Run unit tests only")
message(STATUS "  run_integration_tests - Run integration tests only")
message(STATUS "  test_report - Generate JUnit XML test report")
message(STATUS "")
message(STATUS "Test output directory: ${TEST_OUTPUT_DIR}")

# Project-wide convention (see root CMakeLists.txt): the shared core sources are written
# under QT_NO_KEYWORDS - identifiers like `slots` are used as ordinary variable names, so
# any target that compiles those sources directly must define it too. The GUI/app targets
# that use the Qt `signals`/`slots`/`emit` keywords are NOT in this list and keep the
# default. Every test target below compiles src/core/partition_apfs_writer.cpp (and peers)
# directly and uses Q_SLOTS/Q_EMIT, so QT_NO_KEYWORDS is safe for each.
foreach(_sak_core_test_target
        test_partition_manager_core
        partition_manager_live_certifier
        partition_filesystem_probe_certifier
        file_management_live_certifier
        test_partition_manager_panel
        test_file_management_explorer_panel
        test_file_management_file_system
        test_duplicate_finder_worker
        test_advanced_search_worker
        test_advanced_search_controller
        test_fuzz_apfs_reader)
    if(TARGET ${_sak_core_test_target})
        target_compile_definitions(${_sak_core_test_target} PRIVATE QT_NO_KEYWORDS)
    endif()
endforeach()

# ============================================================================
# ============================================================================
# PowerShell guard tests
# ============================================================================
#
# The shared browser extension's pins (browser/shared-extension against its lock, the store id
# its key derives, no private key) and browser/native-host/register_native_host.ps1 are
# PowerShell, so their guards cannot be exercised from a QtTest binary. Registering them
# here is what makes those guards evidence: the test-registration gate only scans
# test_*.cpp, so a test_*.ps1 left unregistered would sit in the tree looking like
# coverage while never running once -- the precise failure that gate was built to stop.
#
# Both are hermetic: the extension test only reads the tree, and the native-host test copies
# the script under test into a scratch directory and passes a throwaway -RegistryRoot, so
# neither touches the developer's Chrome installation or the committed manifest.
find_program(SAK_PWSH_EXECUTABLE NAMES pwsh)
if(NOT SAK_PWSH_EXECUTABLE)
    message(FATAL_ERROR
            "pwsh was not found, so the PowerShell guard tests could not run. "
            "Refusing to configure a test suite that silently drops them.")
endif()
# CTest is a native parent: unlike a direct PowerShell-to-PowerShell launch, it retains
# the caller's PowerShell 7 module path. Clear only that inherited variable at each
# Windows PowerShell launch so 5.1 initializes its own standard-module search paths.
set(SAK_WINDOWS_POWERSHELL_EXECUTABLE
    "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe")
if(NOT EXISTS "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}")
    message(FATAL_ERROR
            "Windows PowerShell 5.1 was not found, so its redirected-process exit-code "
            "regression test cannot run.")
endif()
add_test(NAME test_partition_manager_live_certifier
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_SOURCE_DIR}/scripts/test_partition_manager_live_certifier.ps1"
                 -CertifierPath "$<TARGET_FILE:partition_manager_live_certifier>"
                 -OutputRoot "${TEST_OUTPUT_DIR}/partition_manager_live_certifier")
set_tests_properties(test_partition_manager_live_certifier PROPERTIES TIMEOUT 120)

# Owner ruling 2026-10-24: no test hooks or escape hatches in production. The release libraries
# and the application are scanned for the partition/filesystem test seams (compiled only under
# SAK_PARTITION_FS_TEST_HOOKS), the AI and assistant-panel seams (SAK_AI_TEST_HOOKS), sak_core's
# own seams (SAK_CORE_TEST_HOOKS), and for the retired SAK_DEV_SOURCE_TREE and
# SAK_AI_POLICY_DISK_OVERRIDE overrides.
add_test(NAME test_release_binary_test_hooks
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_SOURCE_DIR}/scripts/test_release_binary_test_hooks.ps1"
                 -PartitionFsLibrary "$<TARGET_FILE:sak_partition_fs>"
                 -CoreLibrary "$<TARGET_FILE:sak_core>"
                 -AiCoreLibrary "$<TARGET_FILE:sak_ai_core>"
                 -GuiLibrary "$<TARGET_FILE:sak_gui>"
                 -ApplicationExe "$<TARGET_FILE:sak_utility>"
                 -ElevatedHelperExe "$<TARGET_FILE:sak_elevated_helper>")
set_tests_properties(test_release_binary_test_hooks PROPERTIES TIMEOUT 120)

# Every program S.A.K. ships carries its Windows version resource (the UAC prompt names the program
# by its FileDescription): every sak_*.exe the build puts beside sak_utility.exe, read without
# running it.
add_test(NAME test_program_version_resources
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_program_version_resources.ps1"
                 -ProgramDir "$<TARGET_FILE_DIR:sak_utility>"
                 -Version "${PROJECT_VERSION}")
set_tests_properties(test_program_version_resources PROPERTIES TIMEOUT 60)

foreach(_sak_ps_test test_shared_extension test_register_native_host)
    add_test(NAME ${_sak_ps_test}
             COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                     -File "${CMAKE_CURRENT_SOURCE_DIR}/unit/${_sak_ps_test}.ps1")
    set_tests_properties(${_sak_ps_test} PROPERTIES TIMEOUT 300)
endforeach()

add_test(NAME test_run_ctest_no_dialogs
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_run_ctest_no_dialogs.ps1")
set_tests_properties(test_run_ctest_no_dialogs PROPERTIES TIMEOUT 120)

# Every ctest call in the workflows and scripts/ passes --interactive-debug-mode 0, so a test that
# cannot load a DLL exits at once instead of waiting on a Windows error box; the one exemption is
# the nightly's Debug + ASan step, which keeps its crash dumps.
add_test(NAME test_check_ctest_error_mode
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_ctest_error_mode.ps1")
set_tests_properties(test_check_ctest_error_mode PROPERTIES TIMEOUT 120)

# The branding check (owner rule 2026-11-19): the harness product's name in a source comment, in
# capitals, with a repository path, in a program's UTF-16 strings and in the vendored chat UI bundle
# (through the changed-files and the whole-tree scan) fails; Meta's "Muse Spark 1.3"
# passes; a listed third-party binary passes only while its SHA-256 matches. The Windows PowerShell
# twin is registered beside test_process_capture_windows_powershell (pre-commit runs that shell).
add_test(NAME test_check_branding
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_branding.ps1")
set_tests_properties(test_check_branding PROPERTIES TIMEOUT 120)

# The test registration gate's direction 5 against a planted tree (-RepoRoot): a test that builds the
# main window or the AI panel without sak_add_product_resources fails and is named; one with it
# passes; a comment naming the main window and a QMainWindow are not matched.
add_test(NAME test_check_test_registration
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_test_registration.ps1")
set_tests_properties(test_check_test_registration PROPERTIES TIMEOUT 120)

# The import check the CI jobs run before their tests: a real writer CLI without its DLLs is named
# with each, with them it passes, and with its zlib DLL removed again that DLL is named.
add_test(NAME test_check_program_imports
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_program_imports.ps1"
                 -CliPath "$<TARGET_FILE:sak_apfs_writer_cli>")
set_tests_properties(test_check_program_imports PROPERTIES TIMEOUT 120)

# The CI toolchain's pinned downloads: an outage is retried, a 4xx or a wrong file is refused, and a
# cached copy is used only when it is the pinned file.
add_test(NAME test_pinned_download
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_pinned_download.ps1")
set_tests_properties(test_pinned_download PROPERTIES TIMEOUT 60)

# The claim level and the site's words, from synthetic evidence for each outcome.
add_test(NAME test_partition_manager_certification_status
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_certification_status.ps1")
set_tests_properties(test_partition_manager_certification_status PROPERTIES TIMEOUT 180)

# What accepted supplementary rows (v0.9.4: a Windows 10 guest, emulated SATA) add to the site's words.
add_test(NAME test_partition_manager_supplementary_wording
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_supplementary_wording.ps1")
set_tests_properties(test_partition_manager_supplementary_wording PROPERTIES TIMEOUT 120)

# The gate that keeps raw drive serials, UniqueIds and the BIOS serial out of reports (2026-11-17).
add_test(NAME test_check_no_raw_hardware_identifiers
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_no_raw_hardware_identifiers.ps1")
add_test(NAME test_check_no_raw_hardware_identifiers_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_no_raw_hardware_identifiers.ps1")
set_tests_properties(test_check_no_raw_hardware_identifiers test_check_no_raw_hardware_identifiers_windows_powershell
    PROPERTIES TIMEOUT 300)

# The gate that keeps every launch naming its child's working directory (W-D9, 2026-11-20).
add_test(NAME test_check_child_working_directory
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_child_working_directory.ps1")
add_test(NAME test_check_child_working_directory_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_child_working_directory.ps1")
set_tests_properties(test_check_child_working_directory test_check_child_working_directory_windows_powershell
    PROPERTIES TIMEOUT 300)

# The gate that keeps form labels free of a trailing colon (owner rule 2026-11-19; report-only
# for the labels in scripts/label_colon_baseline.txt until the post-merge pass removes them).
add_test(NAME test_check_label_colons
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_label_colons.ps1")
add_test(NAME test_check_label_colons_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_label_colons.ps1")
set_tests_properties(test_check_label_colons test_check_label_colons_windows_powershell
    PROPERTIES TIMEOUT 300)

# The certification rig's Hyper-V backend (v0.9.4): what it sends to the host, with ssh and scp stood in.
add_test(NAME test_partition_manager_rig_hyperv
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_rig_hyperv.ps1")
set_tests_properties(test_partition_manager_rig_hyperv PROPERTIES TIMEOUT 120)

# What the claim checker writes into the certification document, and what it refuses.
add_test(NAME test_partition_manager_release_claims
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_release_claims.ps1")
# 133 s alone on testpc2 (T2 r4 rerun); the first run on the machine at 71% load failed at 150 s. 600 s
# is four times the run alone.
set_tests_properties(test_partition_manager_release_claims PROPERTIES TIMEOUT 600)

# The shared storage helper's answers, with stand-ins for Windows' commands, and that Partition
# Manager's run scripts hide no failure.
add_test(NAME test_partition_manager_storage_helpers
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_storage_helpers.ps1")
set_tests_properties(test_partition_manager_storage_helpers PROPERTIES TIMEOUT 120)

# How the certification rig reaches a physical PC, with stand-ins for ssh and scp. In three parts:
# the whole took about 255 s of its 300 s limit alone on testpc2 (every case starts child
# PowerShells), and ran out under load. The script's own name runs its first part. Bounds, measured
# on testpc2 in T2 under other lanes' load (r4 / r6): targets 62 / 88 s, jobs 180 / 221 s, plans
# 117 / 95 s; the whole script took 507 s at a sustained 100% CPU (coordinator, f9e55649), 1.26x the
# r6 parts' 403 s. Each TIMEOUT is about 3x its part's worst loaded time scaled by that 1.26.
add_test(NAME test_partition_manager_rig_pc_target
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_rig_pc_target.ps1"
                 -Part targets)
set_tests_properties(test_partition_manager_rig_pc_target PROPERTIES TIMEOUT 400)
add_test(NAME test_partition_manager_rig_pc_target_jobs
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_rig_pc_target.ps1"
                 -Part jobs)
set_tests_properties(test_partition_manager_rig_pc_target_jobs PROPERTIES TIMEOUT 900)
add_test(NAME test_partition_manager_rig_pc_target_plans
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_rig_pc_target.ps1"
                 -Part plans)
set_tests_properties(test_partition_manager_rig_pc_target_plans PROPERTIES TIMEOUT 450)

# The operation proof's preparation on the PC, run for real on stand-ins: a run's evidence folder
# is its own, and a stale virtual disk Windows cannot read is removed, not a stop.
add_test(NAME test_partition_manager_operation_proof_prepare
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_operation_proof_prepare.ps1")
set_tests_properties(test_partition_manager_operation_proof_prepare PROPERTIES TIMEOUT 120)

# The final run's chains: the VM rig's and the physical PC's groups at the same time, with a stand-in
# for the group runner (fix round S, H2).
add_test(NAME test_partition_manager_certification_chains
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_certification_chains.ps1")
set_tests_properties(test_partition_manager_certification_chains PROPERTIES TIMEOUT 180)

# The rig takes a sign-in to a certification VM as done only when Windows says so.
add_test(NAME test_partition_manager_rig_sign_in
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_rig_sign_in.ps1")
set_tests_properties(test_partition_manager_rig_sign_in PROPERTIES TIMEOUT 120)

# What the verifier refuses in a certification row's evidence, on synthetic files.
add_test(NAME test_partition_manager_row_evidence
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_row_evidence.ps1")
set_tests_properties(test_partition_manager_row_evidence PROPERTIES TIMEOUT 180)

# Start-Process with redirected output can leave ExitCode null under Windows PowerShell
# 5.1, and sequential pipe reads can deadlock when both streams fill. This hermetic test
# drives the shared ProcessStartInfo seam through exit 0/7, large dual-stream output,
# argument quoting, and a bounded timeout. It also pins the named certification runners to
# that seam and rejects their old scoped capture blocks. Keep each bounded group separate
# under pwsh and Windows PowerShell 5.1: the old aggregate crossed its 60-second deadline
# at different groups on repeated runs, hiding the remaining assertions.
add_test(NAME test_process_capture
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -CoreOnly)
set_tests_properties(test_process_capture PROPERTIES TIMEOUT 60)

add_test(NAME test_process_capture_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -CoreOnly)
set_tests_properties(test_process_capture_windows_powershell PROPERTIES TIMEOUT 60)
add_test(NAME test_check_branding_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_branding.ps1")
set_tests_properties(test_check_branding_windows_powershell PROPERTIES TIMEOUT 120)
add_test(NAME test_check_test_registration_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_test_registration.ps1")
set_tests_properties(test_check_test_registration_windows_powershell PROPERTIES TIMEOUT 120)

add_test(NAME test_process_capture_ownership
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -OwnershipOnly)
add_test(NAME test_process_capture_ownership_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -OwnershipOnly)
add_test(NAME test_process_capture_deadline
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -DeadlineOnly)
add_test(NAME test_process_capture_deadline_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -DeadlineOnly)
add_test(NAME test_process_capture_output
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -OutputOnly)
add_test(NAME test_process_capture_output_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -OutputOnly)
add_test(NAME test_process_capture_stdin
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -StdinOnly)
add_test(NAME test_process_capture_stdin_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -StdinOnly)
add_test(NAME test_process_capture_environment
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -EnvironmentOnly)
add_test(NAME test_process_capture_environment_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_process_capture.ps1"
                 -EnvironmentOnly)
set_tests_properties(
    test_process_capture_ownership
    test_process_capture_ownership_windows_powershell
    test_process_capture_deadline
    test_process_capture_deadline_windows_powershell
    test_process_capture_output
    test_process_capture_output_windows_powershell
    test_process_capture_stdin
    test_process_capture_stdin_windows_powershell
    test_process_capture_environment
    test_process_capture_environment_windows_powershell
    PROPERTIES TIMEOUT 60)

# Coverage reports are evidence only when every child/tool succeeds and every output is fresh.
# Fake native tools make each refusal deterministic without needing an instrumented build.
add_test(NAME test_coverage_runners
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_coverage_runners.ps1")
set_tests_properties(test_coverage_runners PROPERTIES TIMEOUT 300)

add_test(NAME test_coverage_runners_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_coverage_runners.ps1")
set_tests_properties(test_coverage_runners_windows_powershell PROPERTIES TIMEOUT 300)

add_test(NAME test_new_partition_manager_automation_vm_security
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_new_partition_manager_automation_vm_security.ps1")
set_tests_properties(test_new_partition_manager_automation_vm_security PROPERTIES TIMEOUT 120)

add_test(NAME test_new_partition_manager_automation_vm_security_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_new_partition_manager_automation_vm_security.ps1")
set_tests_properties(
    test_new_partition_manager_automation_vm_security_windows_powershell PROPERTIES TIMEOUT 120)

# No script in scripts/ takes a disk down within 15 s of an online scan (volsnap, 2026-11-12):
# every scan sits in a try whose finally is the readback's Wait-RbVolumeScanSettle. Script text and
# stand-ins only; nothing touches a disk.
add_test(NAME test_partition_manager_scan_settle
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_scan_settle.ps1")
set_tests_properties(test_partition_manager_scan_settle PROPERTIES TIMEOUT 120)

add_test(NAME test_partition_manager_scan_settle_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_scan_settle.ps1")
set_tests_properties(test_partition_manager_scan_settle_windows_powershell PROPERTIES TIMEOUT 120)

# A step client's exit code is read while its task may still be writing it. The rows run under
# Windows PowerShell 5.1, so this runs under both.
add_test(NAME test_partition_manager_client_exit_code
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_client_exit_code.ps1")
set_tests_properties(test_partition_manager_client_exit_code PROPERTIES TIMEOUT 120)

add_test(NAME test_partition_manager_client_exit_code_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_partition_manager_client_exit_code.ps1")
set_tests_properties(test_partition_manager_client_exit_code_windows_powershell PROPERTIES TIMEOUT 120)

# The accessibility runtime audit says why a program that refused to start did (its "Fatal:" line,
# which the v0.9.3-rc.1 dry run printed as System.Object[]), and the release readiness gate audits
# a copy of the package that ships, never build/Release. A compiled stand-in plays the program.
add_test(NAME test_accessibility_audit_runner
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_accessibility_audit_runner.ps1")
set_tests_properties(test_accessibility_audit_runner PROPERTIES TIMEOUT 300)

add_test(NAME test_false_green_command_propagation
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_false_green_command_propagation.ps1")
set_tests_properties(test_false_green_command_propagation PROPERTIES TIMEOUT 60)

add_test(NAME test_false_green_command_propagation_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_false_green_command_propagation.ps1")
set_tests_properties(
    test_false_green_command_propagation_windows_powershell PROPERTIES TIMEOUT 60)

# Both run the application THIS build produced, passed from the target, never a path under
# build\Release that may hold some other build's binary; scripts/assert_built_target.ps1
# refuses a missing, misplaced or stale target.
add_test(NAME test_startup_budget
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_startup_budget.ps1"
                 -ExePath "$<TARGET_FILE:sak_utility>")
set_tests_properties(test_startup_budget PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)

# The real application: a second launch on one data folder brings the running instance
# forward and exits; an elevated relaunch (--elevated-relaunch) waits for its launcher.
add_test(NAME test_single_instance_app
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_single_instance_app.ps1"
                 -ExePath "$<TARGET_FILE:sak_utility>")
set_tests_properties(test_single_instance_app PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

add_test(NAME test_windows_runtime_dependencies
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_windows_runtime_dependencies.ps1"
                 -ExePath "$<TARGET_FILE:sak_utility>"
                 -ReleaseDir "$<TARGET_FILE_DIR:sak_utility>")
set_tests_properties(test_windows_runtime_dependencies PROPERTIES TIMEOUT 120)

add_test(NAME test_assert_built_target
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_assert_built_target.ps1")
set_tests_properties(test_assert_built_target PROPERTIES TIMEOUT 60)

# scripts/run_folder_retention.ps1 deletes the run folders of passing certifier and CLI
# image tests (they once held over 1 TB under build/test_results). It deletes directories,
# so its fences are tested under both hosts: they delete through different .NET runtimes.
add_test(NAME test_run_folder_retention
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_run_folder_retention.ps1")
add_test(NAME test_run_folder_retention_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_run_folder_retention.ps1")
set_tests_properties(test_run_folder_retention test_run_folder_retention_windows_powershell
                     PROPERTIES TIMEOUT 60)

# scripts/developer_environment.ps1 chooses which installed Visual Studio the clang-tidy ratchet
# and the coverage build take their toolset from (the build's own, never just the newest: Build
# Tools 2026 beside Visual Studio 2022 stopped the ratchet, 2026-11-28). The choice is tested on
# given instances and through a stand-in vswhere, under both hosts: the ratchet runs it under
# Windows PowerShell, which reads vswhere's JSON differently.
add_test(NAME test_developer_environment
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_developer_environment.ps1")
add_test(NAME test_developer_environment_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_developer_environment.ps1")
set_tests_properties(test_developer_environment test_developer_environment_windows_powershell
                     PROPERTIES TIMEOUT 60)

# cmake/SakVcpkgVisualStudio.cmake gives vcpkg the Visual Studio the build compiles with before
# project() and fails the configure when vcpkg used another (it took the newest on the PC and
# built this tree's libraries with a second toolset, 2026-11-28). Both functions run in CMake's
# script mode on made-up generators, instances and install logs.
add_test(NAME test_vcpkg_visual_studio
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_vcpkg_visual_studio.ps1"
                 -CMake "${CMAKE_COMMAND}")
set_tests_properties(test_vcpkg_visual_studio PROPERTIES TIMEOUT 120)

# scripts/scan_secrets.ps1 gives trufflehog a temporary folder of the scan's own (two pushes at once
# deleted each other's clone and both scans failed, 2026-11-29) and says whether a nonzero exit was
# a finding or the tool failing. The real script runs under Windows PowerShell, as the pre-push
# hook runs it, with stand-ins for gitleaks and trufflehog; two scans are started together.
add_test(NAME test_scan_secrets_temp
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_scan_secrets_temp.ps1")
set_tests_properties(test_scan_secrets_temp PROPERTIES TIMEOUT 300)

# check_powershell_syntax.ps1, the T1 and T2 gate, under both hosts the hook and CI call it from:
# what it refuses (an exit code read after a native command's pipeline is cut short, one variable
# under two casings) and what it passes.
add_test(NAME test_powershell_syntax_gate
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_powershell_syntax_gate.ps1")
add_test(NAME test_powershell_syntax_gate_windows_powershell
         COMMAND "${CMAKE_COMMAND}" -E env --unset=PSModulePath
                 "${SAK_WINDOWS_POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_powershell_syntax_gate.ps1")
set_tests_properties(test_powershell_syntax_gate test_powershell_syntax_gate_windows_powershell
                     PROPERTIES TIMEOUT 120)

# bundle_smartmontools.ps1 accepts a pinned smartctl.exe in a fresh PowerShell 7 session and rewrites
# no tracked file. The re-bundle downloads the pinned installer, so it runs in T4 only.
add_test(NAME test_bundle_smartmontools
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_bundle_smartmontools.ps1")
add_test(NAME test_bundle_smartmontools_rebundle
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_bundle_smartmontools.ps1" -Rebundle)
set_tests_properties(test_bundle_smartmontools PROPERTIES TIMEOUT 60)
set_tests_properties(test_bundle_smartmontools_rebundle PROPERTIES TIMEOUT 300)

# The 7-Zip in the Chocolatey bundle is the pinned release, newer than the copy in Chocolatey's package:
# an update of the bundle that brings the package's own back fails here. Nothing is downloaded.
add_test(NAME test_bundle_7zip
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/bundle_7zip.ps1")
set_tests_properties(test_bundle_7zip PROPERTIES TIMEOUT 60)

# bundle_chat_ui.ps1 refuses a chat UI bundle zip that is not the pinned one, by its name first
# (the real zip is not in the repository; planted zips are refused before anything is unpacked).
add_test(NAME test_bundle_chat_ui
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_bundle_chat_ui.ps1")
set_tests_properties(test_bundle_chat_ui PROPERTIES TIMEOUT 60)

# check_vendor_source_patch.ps1 checks a copy of the chat UI bundle's private source patch against
# its pins (size, SHA-256, file sections), and skips without a path.
add_test(NAME test_check_vendor_source_patch
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_vendor_source_patch.ps1")
set_tests_properties(test_check_vendor_source_patch PROPERTIES TIMEOUT 60)

# The release publisher pin wherever the release checks it: the package verifier, the filesystem
# tool re-pin and release.yml's sign job (its check step run from the workflow file), each on real
# signed files in a process of its own, about 25 of them.
add_test(NAME test_verify_authenticode_signatures
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_verify_authenticode_signatures.ps1")
set_tests_properties(test_verify_authenticode_signatures PROPERTIES TIMEOUT 300)

# sign-exe.ps1 pins who signed the Artifact Signing dlib (Microsoft) and the exe it signed (the
# project publisher): the checks against real signed files, and sign-exe.ps1 run in a sandbox up
# to its dlib check with a stand-in az. Needs a Windows SDK signtool, as sign-exe.ps1 does.
add_test(NAME test_sign_exe_signers
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_sign_exe_signers.ps1")
set_tests_properties(test_sign_exe_signers PROPERTIES TIMEOUT 120)

# The release's download name and SHA256SUMS.txt format, which the Scoop bucket and the Chocolatey
# package update from: the checker release.yml runs, against what the archiver and the stable-alias
# step write and each change that would break them.
add_test(NAME test_check_release_asset_contract
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_check_release_asset_contract.ps1")
set_tests_properties(test_check_release_asset_contract PROPERTIES TIMEOUT 120)

add_test(NAME test_stage_portable_release
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_stage_portable_release.ps1"
                 -BuildDirectory "${CMAKE_BINARY_DIR}" -SkipArchiveContracts)
set_tests_properties(test_stage_portable_release PROPERTIES TIMEOUT 240)

# A package that carries Qt WebEngine ships Chromium's notices (third_party/qtwebengine), byte for
# byte, and one without Qt WebEngine does not: the stager's own check on fixture packages, no build.
add_test(NAME test_stage_chromium_notices
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_stage_chromium_notices.ps1")
set_tests_properties(test_stage_chromium_notices PROPERTIES TIMEOUT 120)

# The staged package's Qt WebEngine process rule (W3c) on synthetic records: a GPU process, a process from outside
# the package and a run with no renderer are each flagged. No build; the live run is test_staged_web_host.
add_test(NAME test_web_engine_process_check
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_web_engine_process_check.ps1")
set_tests_properties(test_web_engine_process_check PROPERTIES TIMEOUT 120)

# A package with the web host glue carries Qt WebEngine's whole runtime and Chromium's locale paks for exactly
# S.A.K.'s UI languages (English: en-US); one without the glue carries nothing of Qt WebEngine. No build.
add_test(NAME test_stage_web_engine_runtime
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_stage_web_engine_runtime.ps1")
set_tests_properties(test_stage_web_engine_runtime PROPERTIES TIMEOUT 120)

# Defender must find nothing in the tests and scripts trees or in the program folder a package is
# staged from: it quarantined a test fixture on testpc2 (2026-11-11), and a flagged file breaks
# any builder, CI runner or technician PC with Defender on.
add_test(NAME test_defender_clean
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_defender_clean.ps1"
                 "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts"
                 "$<TARGET_FILE_DIR:sak_utility>")
set_tests_properties(test_defender_clean PROPERTIES TIMEOUT 900)

# ... and never passes where Defender is not running: with its antivirus answering "off" it fails,
# or with -AllowMissingDefender passes saying nothing was scanned (the nightly turns that into a
# warning). Starts no scan, so it runs in T2.
add_test(NAME test_defender_clean_status
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_defender_clean_status.ps1")
set_tests_properties(test_defender_clean_status PROPERTIES TIMEOUT 120)

add_test(NAME test_release_archive_recovery
         COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                 -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_stage_portable_release.ps1"
                 -BuildDirectory "${CMAKE_BINARY_DIR}" -ArchiveOnly)
set_tests_properties(test_release_archive_recovery PROPERTIES TIMEOUT 180)

find_program(SAK_PYTHON_EXECUTABLE NAMES python3 python)
if(NOT SAK_PYTHON_EXECUTABLE)
    message(FATAL_ERROR
            "Python was not found, so the lizard JavaScript-baseline gate test cannot run.")
endif()
set_tests_properties(test_mbox_python_reader PROPERTIES
    ENVIRONMENT "SAK_TEST_PYTHON=${SAK_PYTHON_EXECUTABLE};SAK_TEST_MBOX_READER=${CMAKE_CURRENT_SOURCE_DIR}/unit/read_mbox_with_python.py")
add_test(NAME test_run_lizard_js_baseline
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_run_lizard_js_baseline.py")
set_tests_properties(test_run_lizard_js_baseline PROPERTIES TIMEOUT 60)

# The form-label colon tool's classifier and its --apply round trip (scripts/remove_label_colons.py).
add_test(NAME test_remove_label_colons
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_remove_label_colons.py")
set_tests_properties(test_remove_label_colons PROPERTIES TIMEOUT 60)

# The hourly repository cleanup (scripts/repository_cleanup.py, .github/workflows/cleanup.yml):
# which runs, artifacts, caches and wip branches it deletes and keeps, its second look before a
# delete, and that a dry run deletes nothing. Fixtures only: no network, no git.
add_test(NAME test_repository_cleanup
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_repository_cleanup.py")
set_tests_properties(test_repository_cleanup PROPERTIES TIMEOUT 60)

add_test(NAME test_mutation_runner
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_mutation_runner.py")
set_tests_properties(test_mutation_runner PROPERTIES TIMEOUT 60)

add_test(NAME test_source_fingerprint
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_source_fingerprint.py")
set_tests_properties(test_source_fingerprint PROPERTIES TIMEOUT 180)

# What a certification step reports it was built from: every tracked file but docs and evidence.
# It runs on each build of this target, and a header that has not changed keeps its timestamp.
add_custom_target(sak_partition_manager_code_digest
    COMMAND "${SAK_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/partition_manager_code_digest.py"
        --root "${CMAKE_SOURCE_DIR}"
        --header "${CMAKE_CURRENT_BINARY_DIR}/partition_manager_code_digest/partition_manager_code_digest.h"
    COMMENT "Working out the code digest for certification evidence"
    VERBATIM
)
add_dependencies(partition_manager_live_certifier sak_partition_manager_code_digest)

add_test(NAME test_partition_manager_matrix_generated
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_SOURCE_DIR}/scripts/generate_partition_manager_matrix.py" --check --root "${CMAKE_SOURCE_DIR}")
set_tests_properties(test_partition_manager_matrix_generated PROPERTIES TIMEOUT 60)

add_test(NAME test_partition_manager_code_digest
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_partition_manager_code_digest.py")
set_tests_properties(test_partition_manager_code_digest PROPERTIES TIMEOUT 120)

# scripts/check_moc_raw_strings.py (T2 static gates): what it catches on planted files, and that its
# reading of a file is moc's: the real moc of this build runs over planted files and over every file
# moc reads that has a raw string literal, and the classes it generates must be the ones the check
# predicts.
add_test(NAME test_moc_raw_strings
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_moc_raw_strings.py"
                 --moc "$<TARGET_FILE:Qt6::moc>")
set_tests_properties(test_moc_raw_strings PROPERTIES TIMEOUT 180)

# The one generator of the TRUSTED web bundle contract (scripts/web_bundle_manifest.py): its
# self-test (format, entry rewrite, the refusals, the drills a stale bundle must fail, agreement
# with the host's fixture bundles), and every bundle under resources/web matching its files.
add_test(NAME test_web_bundle_manifest
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_web_bundle_manifest.py")
set_tests_properties(test_web_bundle_manifest PROPERTIES TIMEOUT 120)
add_test(NAME test_web_bundle_manifests_current
         COMMAND "${SAK_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/web_bundle_manifest.py"
                 --check-all "${CMAKE_SOURCE_DIR}/resources/web")
set_tests_properties(test_web_bundle_manifests_current PROPERTIES TIMEOUT 120)
# The built-in workflow manifest matches what scripts/builtin_flow_manifest.py writes.
add_test(NAME test_builtin_flow_manifest_current
         COMMAND "${SAK_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/builtin_flow_manifest.py"
                 --check --root "${CMAKE_SOURCE_DIR}/resources/flows")
set_tests_properties(test_builtin_flow_manifest_current PROPERTIES TIMEOUT 120)

# The generator of Chromium's notices for Qt WebEngine (scripts/generate_chromium_notices.py, committed
# output third_party/qtwebengine/CHROMIUM_NOTICES.txt): what it lists and leaves out, and what it refuses.
add_test(NAME test_generate_chromium_notices
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_generate_chromium_notices.py")
set_tests_properties(test_generate_chromium_notices PROPERTIES TIMEOUT 120)

add_test(NAME test_cppcheck_qt_slot_classifier
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_cppcheck_qt_slot_classifier.py")
set_tests_properties(test_cppcheck_qt_slot_classifier PROPERTIES TIMEOUT 60)

add_test(NAME test_dialog_buttons_deferred
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_dialog_buttons_deferred.py")
set_tests_properties(test_dialog_buttons_deferred PROPERTIES TIMEOUT 60)

# scripts/check_web_host_test_labels.py (T2 static gates): what it catches on planted trees, and
# that this repository passes it.
add_test(NAME test_web_host_test_labels
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_web_host_test_labels.py")
set_tests_properties(test_web_host_test_labels PROPERTIES TIMEOUT 60)

# scripts/license_headers.py: which files it refuses, and what --fix writes, over planted
# repositories.
add_test(NAME test_license_headers
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_license_headers.py")
set_tests_properties(test_license_headers PROPERTIES TIMEOUT 180)

add_test(NAME test_plural_placeholders
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_plural_placeholders.py")
set_tests_properties(test_plural_placeholders PROPERTIES TIMEOUT 60)

add_test(NAME test_one_byte_format
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_one_byte_format.py")
set_tests_properties(test_one_byte_format PROPERTIES TIMEOUT 60)

add_test(NAME test_user_text_spelling
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_user_text_spelling.py")
set_tests_properties(test_user_text_spelling PROPERTIES TIMEOUT 60)

# What a release ships from other projects: the list .github/workflows/supply-chain.yml sends to
# GitHub and looks up for advisories. Offline: every answer of a service is a fixture.
add_test(NAME test_supply_chain
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_supply_chain.py")
set_tests_properties(test_supply_chain PROPERTIES TIMEOUT 60)

add_test(NAME test_run_clang_tidy
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_run_clang_tidy.py")
set_tests_properties(test_run_clang_tidy PROPERTIES TIMEOUT 60)

# The quality ratchets: clang-tidy findings by identity, the per-subsystem coverage ledger, and
# the generated mutation sweep's survivor baseline. Their parsers and comparisons run on fixtures.
add_test(NAME test_clang_tidy_ratchet
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_clang_tidy_ratchet.py")
set_tests_properties(test_clang_tidy_ratchet PROPERTIES TIMEOUT 60)

add_test(NAME test_ratchet_history
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_ratchet_history.py")
set_tests_properties(test_ratchet_history PROPERTIES TIMEOUT 60)

add_test(NAME test_coverage_ledger
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_coverage_ledger.py")
set_tests_properties(test_coverage_ledger PROPERTIES TIMEOUT 60)

add_test(NAME test_mutation_sweep
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_mutation_sweep.py")
set_tests_properties(test_mutation_sweep PROPERTIES TIMEOUT 60)

add_test(NAME test_apple_filesystem_capability_matrix
         COMMAND "${SAK_PYTHON_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_apple_filesystem_capability_matrix.py")
set_tests_properties(test_apple_filesystem_capability_matrix PROPERTIES TIMEOUT 60)

# ============================================================================
# Web host (docs/WEB_HOST_PLAN.md section 4)
# ============================================================================
# The policy library's suites load no QtWebEngine and run in T2 (product): every rule the host
# applies is proved there. The page suites need a loadable QtWebEngine and a desktop session. They
# exist only with SAK_WEB_HOST, carry the web-runtime label, which no CI tier runs (W0 runs it on a
# test PC), and each requires the web_engine_runtime fixture, test_web_engine_loadable. While no
# loadable runtime exists (W-S1) that fixture dies before main with 0xC0000139 and CTest reports
# every page suite as not run for its failed fixture: the label is red, never a silent pass.
add_executable(test_web_host_policy
    unit/test_web_host_policy.cpp
    fixtures/web_host/web_host_fixtures.qrc
)
set_target_properties(test_web_host_policy PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_policy PRIVATE
    sak_web_host_policy sak_secret_redaction
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
# The static check that product code sets no logging rules reads the source tree.
target_compile_definitions(test_web_host_policy PRIVATE SAK_REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME test_web_host_policy COMMAND test_web_host_policy
         -o "${TEST_OUTPUT_DIR}/test_web_host_policy.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# prepareBeforeApplication clears the inherited Qt variables that name a cache file or folder
# (W-D3) and names each one for the log without its value. It runs before any application object,
# so the suite is its own executable. The policy DLL only; no QtWebEngine.
add_executable(test_web_host_runtime_prepare
    unit/test_web_host_runtime_prepare.cpp
)
set_target_properties(test_web_host_runtime_prepare PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_runtime_prepare PRIVATE
    sak_web_host_policy
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_web_host_runtime_prepare COMMAND test_web_host_runtime_prepare
         -o "${TEST_OUTPUT_DIR}/test_web_host_runtime_prepare.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# A TRUSTED bundle's manifest.json and the policy built from it (hash sources, W-D10): the builder's
# exact text, the format's refusals, the fixture bundles accepted and a changed file refused. No
# QtWebEngine.
add_executable(test_web_host_manifest
    unit/test_web_host_manifest.cpp
    fixtures/web_host/web_host_fixtures.qrc
)
set_target_properties(test_web_host_manifest PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_manifest PRIVATE
    sak_web_host_policy
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_web_host_manifest COMMAND test_web_host_manifest
         -o "${TEST_OUTPUT_DIR}/test_web_host_manifest.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# UNTRUSTED content (W-D11): the shared tag scanner read to the content cap, the document head,
# the RFC 2392 matcher, inlined images, the caps and the text-only rendering. No QtWebEngine.
add_executable(test_web_host_content unit/test_web_host_content.cpp)
set_target_properties(test_web_host_content PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_content PRIVATE
    sak_web_host_policy sak_html_scanner
    Qt6::Core Qt6::Gui Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_web_host_content COMMAND test_web_host_content
         -o "${TEST_OUTPUT_DIR}/test_web_host_content.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# The bridge's guards (W-D14): flood limits, the minimal proxy, the secret guard, the bridge
# world's script. No QtWebEngine.
add_executable(test_web_host_bridge unit/test_web_host_bridge.cpp)
set_target_properties(test_web_host_bridge PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_bridge PRIVATE
    sak_web_host_policy
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_web_host_bridge COMMAND test_web_host_bridge
         -o "${TEST_OUTPUT_DIR}/test_web_host_bridge.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# How a module takes the web host's glue (cmake/SakWebHost.cmake), proved by configuring a probe
# project (no language, so no compiler is looked for) with stand-ins for the two DLLs: a static
# library refused by sak_link_web_host, a static library that links sak_web_host_delayload PRIVATE
# refused, a program on another C runtime refused, and the accepted forms passing the tree-wide
# check. Each case stops its own configure, so nothing is generated or built. No QtWebEngine.
# tests/cmake_probes/run_configure.cmake runs the configure and fails the case with
# SAK_PROBE_TEMP_LEFT if it leaves anything in the test's TEMP (MSBuild's MSBuildTemp included).
# Each case and what its output must show ("~" is any run of white space: CMake wraps the text
# of an error message).
set(_sak_web_host_link_probe_cases
    "static_library_refused:probe_static~is~a~STATIC_LIBRARY"
    "private_interface_refused:probe_private~links~sak_web_host_delayload~PRIVATE"
    "other_runtime_refused:probe_runtime_exe~uses~the~C~runtime~'MultiThreaded'"
    "accepted:Web host glue delay-loaded by 4 targets")
foreach(_sak_probe IN LISTS _sak_web_host_link_probe_cases)
    string(FIND "${_sak_probe}" ":" _sak_probe_colon)
    string(SUBSTRING "${_sak_probe}" 0 ${_sak_probe_colon} _sak_probe_case)
    math(EXPR _sak_probe_colon "${_sak_probe_colon} + 1")
    string(SUBSTRING "${_sak_probe}" ${_sak_probe_colon} -1 _sak_probe_expected)
    string(REPLACE "~" "[ \t\r\n]+" _sak_probe_expected "${_sak_probe_expected}")
    add_test(NAME test_web_host_link_${_sak_probe_case}
             COMMAND "${CMAKE_COMMAND}"
                     "-DPROBE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/web_host_link"
                     "-DPROBE_BINARY_DIR=${TEST_OUTPUT_DIR}/web_host_link_probe/${_sak_probe_case}"
                     "-DPROBE_GENERATOR=${CMAKE_GENERATOR}"
                     "-DSAK_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                     "-DSAK_PROBE_CASE=${_sak_probe_case}"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/run_configure.cmake")
    set_tests_properties(test_web_host_link_${_sak_probe_case} PROPERTIES
        PASS_REGULAR_EXPRESSION "${_sak_probe_expected}"
        FAIL_REGULAR_EXPRESSION "SAK_PROBE_TEMP_LEFT"
        TIMEOUT 120)
endforeach()

# A program that links a library of views through sak_web_host_delayload but makes no view links
# with no LNK4199 ("/DELAYLOAD ignored; no imports found"), linker warnings as errors: a probe
# project with stand-in DLLs, configured and built by tests/cmake_probes/web_host_unused_link/
# run.cmake (it needs the compiler, so it takes a minute). No QtWebEngine. Anything it leaves in
# the test's TEMP fails it with SAK_PROBE_TEMP_LEFT (tests/cmake_probes/probe_temp.cmake).
add_test(NAME test_web_host_link_unused_program
         COMMAND "${CMAKE_COMMAND}"
                 "-DSAK_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                 "-DPROBE_BINARY_DIR=${TEST_OUTPUT_DIR}/web_host_unused_link_probe"
                 "-DPROBE_GENERATOR=${CMAKE_GENERATOR}"
                 "-DPROBE_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/web_host_unused_link/run.cmake")
set_tests_properties(test_web_host_link_unused_program PROPERTIES
    PASS_REGULAR_EXPRESSION "SAK_WEB_HOST_UNUSED_LINK_OK"
    FAIL_REGULAR_EXPRESSION "SAK_WEB_HOST_UNUSED_LINK_FAILED;SAK_PROBE_TEMP_LEFT"
    TIMEOUT 300)

# The same probe project, its other half: a program that imports DATA from the glue through the
# library of views cannot link with the delay load (LNK1194), and links once it imports the glue
# normally (sak_web_host_import_normally), as the page suites do. Its own scratch folder.
add_test(NAME test_web_host_link_data_import
         COMMAND "${CMAKE_COMMAND}"
                 "-DSAK_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                 "-DPROBE_BINARY_DIR=${TEST_OUTPUT_DIR}/web_host_data_import_probe"
                 "-DPROBE_GENERATOR=${CMAKE_GENERATOR}"
                 "-DPROBE_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                 -DPROBE_STEP=data
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/web_host_unused_link/run.cmake")
set_tests_properties(test_web_host_link_data_import PROPERTIES
    PASS_REGULAR_EXPRESSION "SAK_WEB_HOST_DATA_IMPORT_OK"
    FAIL_REGULAR_EXPRESSION "SAK_WEB_HOST_DATA_IMPORT_FAILED;SAK_PROBE_TEMP_LEFT"
    TIMEOUT 300)

# Each test's own TMP and TEMP folder and the temp_leak fixture (cmake/SakTestTempFolders.cmake;
# SAK_TEST_TEMP_ROOT below), proved by configuring a probe project (no language, so no compiler is
# looked for) whose tests are never run: three tests and the fixture's two, given folders, pass
# the check, which counts them and the three that require the fixture; a test given none, in the
# top directory or a subdirectory, a marker naming another test, a TEMP that is not the TMP, a
# TEMP changed by ENVIRONMENT_MODIFICATION, a GIT_CEILING_DIRECTORIES that is not the root and a
# test whose FIXTURES_REQUIRED was set again without the fixture each stop configure, naming the
# test. The probe reads the module from the source tree.
# tests/cmake_probes/run_configure.cmake runs the configure and fails the case with
# SAK_PROBE_TEMP_LEFT if it leaves anything in the test's TEMP (MSBuild's MSBuildTemp included).
# Each case and what its output must show ("~" is any run of white space: CMake wraps the text of
# an error message).
set(_sak_temp_folder_probe_cases
    "accepted:probe_b~has~TMP~and~TEMP~.*whose~marker~names~it.*Test~temporary~folders:~5~tests~in~all~directories.*Test~temporary~leaks:~3~tests~require~the~temp_leak~fixture,~set~up~by~temp_leak_reset~and~cleaned~up~by~temp_leak_check"
    "unlisted_refused:would~write~to~the~user's~%TEMP%:~probe_unlisted[\r\n]"
    "subdirectory_refused:would~write~to~the~user's~%TEMP%:~probe_sub[\r\n]"
    "wrong_marker_refused:would~write~to~the~user's~%TEMP%:~probe_b[\r\n]"
    "tmp_temp_differ_refused:would~write~to~the~user's~%TEMP%:~probe_b[\r\n]"
    "modification_refused:would~write~to~the~user's~%TEMP%:~probe_b[\r\n]"
    "ceiling_refused:not~have~GIT_CEILING_DIRECTORIES~set~to~.*the~checkout~around~the~build:~probe_b[\r\n]"
    "unrequired_refused:do~not~require~the~temp_leak~fixture,~so~nothing~would~find~what~they~leave~in~their~temporary~folder:~probe_b[\r\n]")
foreach(_sak_probe IN LISTS _sak_temp_folder_probe_cases)
    string(FIND "${_sak_probe}" ":" _sak_probe_colon)
    string(SUBSTRING "${_sak_probe}" 0 ${_sak_probe_colon} _sak_probe_case)
    math(EXPR _sak_probe_colon "${_sak_probe_colon} + 1")
    string(SUBSTRING "${_sak_probe}" ${_sak_probe_colon} -1 _sak_probe_expected)
    string(REPLACE "~" "[ \t\r\n]+" _sak_probe_expected "${_sak_probe_expected}")
    add_test(NAME test_temp_folders_${_sak_probe_case}
             COMMAND "${CMAKE_COMMAND}"
                     "-DPROBE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/test_temp_folders"
                     "-DPROBE_BINARY_DIR=${TEST_OUTPUT_DIR}/test_temp_folders_probe/${_sak_probe_case}"
                     "-DPROBE_GENERATOR=${CMAKE_GENERATOR}"
                     "-DSAK_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                     "-DSAK_PROBE_CASE=${_sak_probe_case}"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/run_configure.cmake")
    set_tests_properties(test_temp_folders_${_sak_probe_case} PROPERTIES
        PASS_REGULAR_EXPRESSION "${_sak_probe_expected}"
        FAIL_REGULAR_EXPRESSION "SAK_PROBE_TEMP_LEFT"
        TIMEOUT 120)
endforeach()
set_tests_properties(test_temp_folders_accepted PROPERTIES
    FAIL_REGULAR_EXPRESSION "CMake Error;SAK_PROBE_TEMP_LEFT")

# The temp_leak fixture's reset and check (cmake/temp_leak.cmake) on a probe root of their own
# under the test output folder: the reset leaves what this account may not delete (a DENY ACE on
# its own SID), says so and passes, and its stamp lists every path left; the check then passes, and
# fails on a file made afterwards inside the folder that was left, naming it and not what was
# there before. The probe removes its DENY ACEs and its root whatever happens.
add_test(NAME test_temp_leak_tolerated
         COMMAND "${CMAKE_COMMAND}" "-DSAK_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                 "-DSAK_PROBE_ROOT=${TEST_OUTPUT_DIR}/test_temp_leak_tolerated"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake_probes/temp_leak_tolerated/run.cmake")
set_tests_properties(test_temp_leak_tolerated PROPERTIES
    PASS_REGULAR_EXPRESSION "SAK_TEMP_LEAK_TOLERATED_OK"
    FAIL_REGULAR_EXPRESSION "SAK_TEMP_LEAK_TOLERATED_FAILED"
    TIMEOUT 120)

# The tag scanner for untrusted html (sak_html_scanner): its table, a fixed-seed property check,
# linear time on adversarial input and the text reducer. Links the scanner and QtCore only, as the
# library does.
add_executable(test_html_scanner
    unit/test_html_scanner.cpp
    support/html_scanner_invariants.h
)
set_target_properties(test_html_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_html_scanner PRIVATE
    sak_html_scanner
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_html_scanner COMMAND test_html_scanner
         -o "${TEST_OUTPUT_DIR}/test_html_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# test_fuzz_html_scanner - deterministic mutation-fuzz of the tag scanner (sak::html::sanitizeHtml),
# on the reusable fuzz core, with the invariants the property check in test_html_scanner shares.
add_executable(test_fuzz_html_scanner
    unit/test_fuzz_html_scanner.cpp
    fuzz/fuzz_harness.h
    support/html_scanner_invariants.h
)
set_target_properties(test_fuzz_html_scanner PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_fuzz_html_scanner PRIVATE
    sak_html_scanner
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_fuzz_html_scanner COMMAND test_fuzz_html_scanner
         -o "${TEST_OUTPUT_DIR}/test_fuzz_html_scanner.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

add_executable(test_web_host_theme unit/test_web_host_theme.cpp)
set_target_properties(test_web_host_theme PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_theme PRIVATE
    sak_web_host_policy sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
    Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS}
)
add_test(NAME test_web_host_theme COMMAND test_web_host_theme
         -o "${TEST_OUTPUT_DIR}/test_web_host_theme.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# The folders a run keeps below the data folder: the DACLs of the run folder and of the web host's
# folder in it (every ACE read: no write right outside SYSTEM, Administrators and, not elevated, the
# person running it), both gone at exit even as the working directory, and the web host's empty,
# never a link, and not blocked by one another account left (W-D7). No QtWebEngine.
add_executable(test_app_paths_run_folder unit/test_app_paths_run_folder.cpp)
set_target_properties(test_app_paths_run_folder PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_app_paths_run_folder PRIVATE
    sak_web_host_policy sak_foundation
    Qt6::Core Qt6::Test ${PLATFORM_LIBS}
)

add_test(NAME test_app_paths_run_folder COMMAND test_app_paths_run_folder
         -o "${TEST_OUTPUT_DIR}/test_app_paths_run_folder.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

# The web host's DLL layout as the built files declare it (R5): the program imports the policy DLL
# normally and nothing of QtWebEngine; the policy DLL imports nothing of QtWebEngine; the glue,
# when built, shares the policy DLL. Read from the import tables, nothing loaded, so it runs in T2.
add_executable(test_web_host_dll_layout
    unit/test_web_host_dll_layout.cpp
    support/pe_import_names.h
)
set_target_properties(test_web_host_dll_layout PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
)
target_link_libraries(test_web_host_dll_layout PRIVATE Qt6::Core Qt6::Test ${PLATFORM_LIBS})
target_compile_definitions(test_web_host_dll_layout PRIVATE
    SAK_WEB_HOST_BUILT=$<BOOL:${SAK_WEB_HOST}>)
# It reads the files these targets write: they are built first.
add_dependencies(test_web_host_dll_layout sak_utility sak_web_host_policy)
if(SAK_WEB_HOST)
    add_dependencies(test_web_host_dll_layout sak_web_host)
endif()
add_test(NAME test_web_host_dll_layout COMMAND test_web_host_dll_layout
         -o "${TEST_OUTPUT_DIR}/test_web_host_dll_layout.txt,txt" -o -,txt
         WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

if(SAK_WEB_HOST)
    # The page suites start Qt's own QtWebEngineProcess.exe and read its resources from the Qt
    # prefix the build found, not from beside the tests (windeployqt stages none of WebEngine's
    # runtime there yet; W3 decides the package's layout). A missing file fails configure.
    get_target_property(_sak_webengine_core Qt6::WebEngineCore IMPORTED_LOCATION_RELEASE)
    if(NOT _sak_webengine_core)
        get_target_property(_sak_webengine_core Qt6::WebEngineCore IMPORTED_LOCATION)
    endif()
    if(NOT _sak_webengine_core OR NOT EXISTS "${_sak_webengine_core}")
        message(FATAL_ERROR "SAK_WEB_HOST is ON but Qt6WebEngineCore.dll was not found")
    endif()
    get_filename_component(_sak_webengine_bin "${_sak_webengine_core}" DIRECTORY)
    get_filename_component(_sak_webengine_prefix "${_sak_webengine_bin}" DIRECTORY)
    set(_sak_webengine_process "${_sak_webengine_bin}/QtWebEngineProcess.exe")
    set(_sak_webengine_resources "${_sak_webengine_prefix}/resources")
    set(_sak_webengine_locales "${_sak_webengine_prefix}/translations/qtwebengine_locales")
    foreach(_sak_webengine_file IN ITEMS "${_sak_webengine_process}"
            "${_sak_webengine_resources}/icudtl.dat" "${_sak_webengine_locales}/en-US.pak")
        if(NOT EXISTS "${_sak_webengine_file}")
            message(FATAL_ERROR "SAK_WEB_HOST is ON but ${_sak_webengine_file} is missing")
        endif()
    endforeach()
    # A known font (an OFL font kept for the tests only, THIRD_PARTY_LICENSES.md): the offscreen
    # platform's font database reads QT_QPA_FONTDIR, and each page suite also makes it the
    # application font, so pixels and layout do not depend on the PC. The Skia category's warnings
    # under offscreen are silenced here, in the tests' own environment, once W0 names the category
    # (never in product code: test_web_host_policy::productCode_setsNoLoggingRules).
    set(_sak_web_host_fixture_fonts "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/web_host/fonts")
    set(_sak_web_runtime_environment
        "QTWEBENGINEPROCESS_PATH=${_sak_webengine_process}"
        "QTWEBENGINE_RESOURCES_PATH=${_sak_webengine_resources}"
        "QTWEBENGINE_LOCALES_PATH=${_sak_webengine_locales}"
        "QT_QPA_FONTDIR=${_sak_web_host_fixture_fonts}")
    # The page suites link sak_web_host.dll NORMALLY, not through sak_link_web_host: they reach
    # the live QWebEnginePage behind WebHostView (exported for them), which a delay-loading module
    # could not (LNK1194, a data import). They also link sak_gui, which carries the delay-load form
    # once a view lives in it, so each says so (sak_web_host_import_normally) and takes no
    # /DELAYLOAD from it. test_web_host_loading below takes the glue as the program will.
    set(_sak_web_runtime_links
        sak_web_host sak_web_host_loader
        sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::Widgets Qt6::WebEngineCore Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Test
        ${PLATFORM_LIBS})

    # The glue taken as the program takes it (sak_link_web_host): nothing of QtWebEngine at start,
    # the glue a delay import only, and a missing glue the plain message, not a crash (a probe
    # copy of itself in a folder without sak_web_host.dll). Needs no loadable QtWebEngine, so it is
    # an ordinary product suite wherever the glue is built.
    add_executable(test_web_host_loading
        unit/test_web_host_loading.cpp
        support/pe_import_names.h
    )
    set_target_properties(test_web_host_loading PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_web_host_loading PRIVATE
        sak_foundation Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS})
    sak_link_web_host(test_web_host_loading)
    add_test(NAME test_web_host_loading COMMAND test_web_host_loading
             -o "${TEST_OUTPUT_DIR}/test_web_host_loading.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

    # The same suite with the glue taken as a static library of views will take it (sak_gui):
    # the library links sak_web_host_delayload PUBLIC and asks for the web host; this program
    # links only the library and gets the delay load, the loader and both DLLs through it.
    add_library(test_support_web_host_delayload STATIC
        support/web_host_delayload_library.cpp
        support/web_host_delayload_library.h)
    target_link_libraries(test_support_web_host_delayload PUBLIC sak_web_host_delayload)
    add_executable(test_web_host_loading_library
        unit/test_web_host_loading.cpp
        support/pe_import_names.h
    )
    set_target_properties(test_web_host_loading_library PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_compile_definitions(test_web_host_loading_library PRIVATE
        SAK_WEB_HOST_THROUGH_LIBRARY)
    target_link_libraries(test_web_host_loading_library PRIVATE
        test_support_web_host_delayload
        sak_foundation Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS})
    add_test(NAME test_web_host_loading_library COMMAND test_web_host_loading_library
             -o "${TEST_OUTPUT_DIR}/test_web_host_loading_library.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

    add_executable(test_web_engine_loadable unit/test_web_engine_loadable.cpp)
    set_target_properties(test_web_engine_loadable PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_web_engine_loadable PRIVATE ${_sak_web_runtime_links})
    sak_web_host_import_normally(test_web_engine_loadable)
    add_test(NAME test_web_engine_loadable COMMAND test_web_engine_loadable
             -o "${TEST_OUTPUT_DIR}/test_web_engine_loadable.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    set_tests_properties(test_web_engine_loadable PROPERTIES
        FIXTURES_SETUP web_engine_runtime
        ENVIRONMENT "${_sak_web_runtime_environment}"
        TIMEOUT 120)

    add_executable(test_web_host_pages
        unit/test_web_host_pages.cpp
        fixtures/web_host/web_host_fixtures.qrc
    )
    set_target_properties(test_web_host_pages PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_web_host_pages PRIVATE ${_sak_web_runtime_links})
    sak_web_host_import_normally(test_web_host_pages)
    # The remote-debugging case probes the port it asked for (QTcpSocket).
    target_link_libraries(test_web_host_pages PRIVATE Qt6::Network)
    target_compile_definitions(test_web_host_pages PRIVATE
        SAK_WEB_HOST_FIXTURE_FONT="${_sak_web_host_fixture_fonts}/FiraMono-Medium.ttf")
    add_test(NAME test_web_host_pages COMMAND test_web_host_pages
             -o "${TEST_OUTPUT_DIR}/test_web_host_pages.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

    # The Workflows canvas page live: the adapter's view, the page's start-up messages, the
    # selection opened and drawn, nothing refused. It takes the glue as the program does
    # (sak_link_web_host: webHostAvailability, then createWebHostView, the glue a delay import);
    # it reads the page through Qt WebEngine's own QWebEngineView, never through WebHostView.
    add_executable(test_flows_canvas_page
        unit/test_flows_canvas_page.cpp
        unit/flow_test_support.h
        ../resources/web_flows.qrc
    )
    set_target_properties(test_flows_canvas_page PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_flows_canvas_page PRIVATE
        sak_flow sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::Widgets Qt6::WebEngineCore Qt6::WebEngineWidgets Qt6::Test
        ${PLATFORM_LIBS})
    sak_link_web_host(test_flows_canvas_page)
    target_include_directories(test_flows_canvas_page PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(test_flows_canvas_page PRIVATE
        SAK_WEB_HOST_FIXTURE_FONT="${_sak_web_host_fixture_fonts}/FiraMono-Medium.ttf")
    add_test(NAME test_flows_canvas_page COMMAND test_flows_canvas_page
             -o "${TEST_OUTPUT_DIR}/test_flows_canvas_page.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

    add_executable(test_web_host_app_folder
        unit/test_web_host_app_folder.cpp
        fixtures/web_host/web_host_fixtures.qrc
    )
    set_target_properties(test_web_host_app_folder PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_web_host_app_folder PRIVATE ${_sak_web_runtime_links})
    sak_web_host_import_normally(test_web_host_app_folder)
    add_test(NAME test_web_host_app_folder COMMAND test_web_host_app_folder
             -o "${TEST_OUTPUT_DIR}/test_web_host_app_folder.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

    add_executable(test_web_host_elevated_sandbox
        unit/test_web_host_elevated_sandbox.cpp
        fixtures/web_host/web_host_fixtures.qrc
    )
    set_target_properties(test_web_host_elevated_sandbox PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_web_host_elevated_sandbox PRIVATE ${_sak_web_runtime_links})
    sak_web_host_import_normally(test_web_host_elevated_sandbox)
    add_test(NAME test_web_host_elevated_sandbox COMMAND test_web_host_elevated_sandbox
             -o "${TEST_OUTPUT_DIR}/test_web_host_elevated_sandbox.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")

    # The chat view on the real vendored bundle (UI1), made by the product's own factory, so it
    # takes the glue as the program does (through sak_gui, delay-loaded): it reads nothing of
    # WebHostView's own. Run at 100 % and again at a 150 % device scale; each run saves its
    # screen scenes under test_results/ui1-shots.
    add_executable(test_ai_chat_pages
        unit/test_ai_chat_pages.cpp
        ../resources/web_chat.qrc
        ../resources/ai_chat_mark.qrc
    )
    set_target_properties(test_ai_chat_pages PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_ai_chat_pages PRIVATE
        sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::Widgets Qt6::WebEngineCore Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Test
        ${PLATFORM_LIBS})
    target_include_directories(test_ai_chat_pages PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
    target_compile_definitions(test_ai_chat_pages PRIVATE
        SAK_WEB_HOST_FIXTURE_FONT="${_sak_web_host_fixture_fonts}/FiraMono-Medium.ttf")
    add_test(NAME test_ai_chat_pages COMMAND test_ai_chat_pages
             -o "${TEST_OUTPUT_DIR}/test_ai_chat_pages.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    add_test(NAME test_ai_chat_pages_150 COMMAND test_ai_chat_pages
             -o "${TEST_OUTPUT_DIR}/test_ai_chat_pages_150.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    set_tests_properties(test_ai_chat_pages PROPERTIES
        ENVIRONMENT "${_sak_web_runtime_environment};SAK_UI1_SHOTS_DIR=${TEST_OUTPUT_DIR}/ui1-shots/100")
    set_tests_properties(test_ai_chat_pages_150 PROPERTIES
        ENVIRONMENT "${_sak_web_runtime_environment};QT_SCALE_FACTOR=1.5;SAK_UI1_SHOTS_DIR=${TEST_OUTPUT_DIR}/ui1-shots/150")
    set_tests_properties(test_ai_chat_pages test_ai_chat_pages_150 PROPERTIES
        FIXTURES_REQUIRED web_engine_runtime
        RUN_SERIAL TRUE
        TIMEOUT 600)

    # The REAL AiAssistantPanel with the web host (the shipped build's chat wiring): the Chat
    # mount detaches the old chat's turn slots from the model client, the Workflows tab joins the
    # chat's host before Chat was shown, and a smoke turn runs through the keyless "custom" row on
    # a loopback server. web-runtime, like the page suites: only that label's job builds with the
    # web host. Chats go to the conversation store's test root (its hooked source); the portable
    # data files it writes are restored.
    add_executable(test_ai_panel_web_mount
        unit/test_ai_panel_web_mount.cpp
        unit/flow_test_support.h
        support/loopback_http_server.h
        support/loopback_model_vendor.h
        ${SAK_AI_CONVERSATION_STORE_TEST_HOOK_SOURCES}
        # As in test_ai_assistant_panel_tool_dispatch: the raw/image-filesystem bridge stays out
        # of the link; nothing here searches files.
        ${CMAKE_CURRENT_SOURCE_DIR}/stubs/file_management_bridge_search_stub.cpp
    )
    sak_add_product_resources(test_ai_panel_web_mount)
    set_target_properties(test_ai_panel_web_mount PROPERTIES
        AUTOMOC ON
        AUTOUIC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_ai_panel_web_mount PRIVATE
        sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::CorePrivate Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::Xml
        Qt6::WebEngineCore Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Test Threads::Threads
        ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA sak_lzfse ${PLATFORM_LIBS})
    target_include_directories(test_ai_panel_web_mount PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/include
        ${CMAKE_SOURCE_DIR}/src/third_party/qrcodegen
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    # Its own main(), as in test_ai_chat_pages, loads the page suites' fixture font.
    target_compile_definitions(test_ai_panel_web_mount PRIVATE
        SAK_AI_TEST_HOOKS
        SAK_WEB_HOST_FIXTURE_FONT="${_sak_web_host_fixture_fonts}/FiraMono-Medium.ttf")
    add_test(NAME test_ai_panel_web_mount COMMAND test_ai_panel_web_mount
             -o "${TEST_OUTPUT_DIR}/test_ai_panel_web_mount.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    set_tests_properties(test_ai_panel_web_mount PROPERTIES
        ENVIRONMENT "${_sak_web_runtime_environment}"
        FIXTURES_REQUIRED web_engine_runtime
        RUN_SERIAL TRUE
        TIMEOUT 600)

    # The escape probes on the real chat view (release evidence: the chat renders untrusted model
    # output). The view, the glue, the bundle and its CSP are the product's, made as in
    # test_ai_chat_pages; fixtures/web_host/escape_probes.js (the web view spike's probe set) runs in
    # the page's main world while the host's refusals and the sockets of the process tree
    # (iphlpapi, in PLATFORM_LIBS) are read. A test target only: never staged, never packaged,
    # never in the program manifest.
    add_executable(test_ai_chat_escape_probes
        unit/test_ai_chat_escape_probes.cpp
        support/process_tree_endpoints.h
        ../resources/web_chat.qrc
        ../resources/ai_chat_mark.qrc
    )
    set_target_properties(test_ai_chat_escape_probes PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_ai_chat_escape_probes PRIVATE
        sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::Widgets Qt6::WebEngineCore Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Test
        ${PLATFORM_LIBS})
    target_include_directories(test_ai_chat_escape_probes PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include)
    target_compile_definitions(test_ai_chat_escape_probes PRIVATE
        SAK_WEB_HOST_FIXTURE_FONT="${_sak_web_host_fixture_fonts}/FiraMono-Medium.ttf"
        SAK_ESCAPE_PROBES_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/web_host/escape_probes.js")
    add_test(NAME test_ai_chat_escape_probes COMMAND test_ai_chat_escape_probes
             -o "${TEST_OUTPUT_DIR}/test_ai_chat_escape_probes.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    # Up to 80 s for the page to be ready, 120 s for the probes, 10 s for the host: 420 s leaves
    # margin on a loaded test PC.
    set_tests_properties(test_ai_chat_escape_probes PROPERTIES
        ENVIRONMENT "${_sak_web_runtime_environment}"
        FIXTURES_REQUIRED web_engine_runtime
        RUN_SERIAL TRUE
        TIMEOUT 420)

    # One page suite at a time on the desktop: each shows windows and clicks into a page. The
    # snapshot of the user's folders takes a while on a well-used profile.
    set_tests_properties(test_web_host_pages test_web_host_app_folder
        test_web_host_elevated_sandbox test_flows_canvas_page PROPERTIES
        FIXTURES_REQUIRED web_engine_runtime
        ENVIRONMENT "${_sak_web_runtime_environment}"
        RUN_SERIAL TRUE)
    set_tests_properties(test_web_host_app_folder PROPERTIES TIMEOUT 600)

    # The staged package (W3): a package staged from this build runs these page suites from its own
    # folder with Qt WebEngine's paths unset, every Qt WebEngine process runs from the package, no GPU
    # process runs, and the app-folder snapshot holds. web-runtime, like the suites it runs.
    add_test(NAME test_staged_web_host
             COMMAND "${SAK_PWSH_EXECUTABLE}" -NoProfile -NonInteractive
                     -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test_staged_web_host.ps1"
                     -BuildDirectory "${CMAKE_BINARY_DIR}")
    set_tests_properties(test_staged_web_host PROPERTIES
        FIXTURES_REQUIRED web_engine_runtime
        RUN_SERIAL TRUE
        TIMEOUT 1500)

    # The Email Inspector's preview on the real UNTRUSTED view, and with the web host refusing to
    # start (the debugging variable set for that program only). Offscreen, standard user.
    add_executable(test_email_preview_pages
        unit/test_email_preview_pages.cpp
        support/pst_fixture.h
    )
    set_target_properties(test_email_preview_pages PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_email_preview_pages PRIVATE ${_sak_web_runtime_links})
    target_include_directories(test_email_preview_pages PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    add_test(NAME test_email_preview_pages COMMAND test_email_preview_pages
             -o "${TEST_OUTPUT_DIR}/test_email_preview_pages.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    # These two take the glue only as the application does, through sak_gui
    # (sak_web_host_delayload), and name no QtWebEngine type: nothing of it is imported at start,
    # so each can assert that nothing of it is loaded before the first HTML message.
    set(_sak_email_preview_delayload_links
        sak_gui sak_ai_core sak_win32mcp sak_core sak_partition_fs sak_foundation
        Qt6::Core Qt6::Widgets Qt6::Test ${PLATFORM_LIBS})
    add_executable(test_email_preview_unavailable
        unit/test_email_preview_unavailable.cpp
        support/web_engine_modules.h
    )
    set_target_properties(test_email_preview_unavailable PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_email_preview_unavailable PRIVATE
        ${_sak_email_preview_delayload_links})
    add_test(NAME test_email_preview_unavailable COMMAND test_email_preview_unavailable
             -o "${TEST_OUTPUT_DIR}/test_email_preview_unavailable.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    add_executable(test_email_preview_loading
        unit/test_email_preview_loading.cpp
        support/pst_fixture.h
        support/web_engine_modules.h
    )
    set_target_properties(test_email_preview_loading PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
    )
    target_link_libraries(test_email_preview_loading PRIVATE ${_sak_email_preview_delayload_links})
    add_test(NAME test_email_preview_loading COMMAND test_email_preview_loading
             -o "${TEST_OUTPUT_DIR}/test_email_preview_loading.txt,txt" -o -,txt
             WORKING_DIRECTORY "${TEST_OUTPUT_DIR}")
    set_tests_properties(test_email_preview_pages test_email_preview_loading PROPERTIES
        FIXTURES_REQUIRED web_engine_runtime
        ENVIRONMENT "${_sak_web_runtime_environment};QT_QPA_PLATFORM=offscreen"
        RUN_SERIAL TRUE
        TIMEOUT 600)
    set_tests_properties(test_email_preview_unavailable PROPERTIES
        FIXTURES_REQUIRED web_engine_runtime
        ENVIRONMENT "${_sak_web_runtime_environment};QT_QPA_PLATFORM=offscreen;QTWEBENGINE_REMOTE_DEBUGGING=9222")
endif()

# The browser extension's node suites moved with the extension to chrome-control-mcp, whose
# extension serves S.A.K. too (owner ruling 2026-11-17); S.A.K. pins the shared build it
# ships with test_shared_extension.

# ProcessRunner now owns one atomic Windows Job. Every target compiling its
# implementation needs the same compiled Job owner; direct Job-source targets
# already provide it and must not link a second copy. Derive this from actual
# target sources so new consumers cannot silently omit containment at link time.
# Tests take ProcessRunner from sak_foundation, which archives the Job with it, so
# this only acts on a target that compiles process_runner.cpp itself.
get_property(_sak_runner_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set(_sak_runner_job_link_count 0)
foreach(_sak_runner_target IN LISTS _sak_runner_targets)
    get_target_property(_sak_runner_sources "${_sak_runner_target}" SOURCES)
    if(NOT _sak_runner_sources)
        continue()
    endif()
    set(_sak_has_runner_source FALSE)
    set(_sak_has_direct_job_source FALSE)
    foreach(_sak_runner_source IN LISTS _sak_runner_sources)
        get_filename_component(_sak_runner_basename "${_sak_runner_source}" NAME)
        if(_sak_runner_basename STREQUAL "process_runner.cpp")
            set(_sak_has_runner_source TRUE)
        elseif(_sak_runner_basename STREQUAL "windows_process_job.cpp")
            set(_sak_has_direct_job_source TRUE)
        endif()
    endforeach()
    if(_sak_has_runner_source AND NOT _sak_has_direct_job_source)
        target_link_libraries("${_sak_runner_target}" PRIVATE sak_windows_process_job)
        math(EXPR _sak_runner_job_link_count "${_sak_runner_job_link_count} + 1")
    endif()
endforeach()
message(STATUS "ProcessRunner Windows Job linked to ${_sak_runner_job_link_count} test targets")

# ============================================================================
# CTest labels, resource locks and serial runs (owner ruling 2026-10-24)
# ============================================================================
#
# Every registered test carries exactly one tier label; tests/README.md maps each label to its
# tier (AGENTS.md "The gate"). A native QtTest executable defaults to `product`. A script test
# must be listed by name below, and configure FAILS for a test that is neither a native test
# target nor listed, and for a listed name that is not registered: a script test that silently
# lands in a tier nobody runs is the dead-test failure the test-registration gate exists to stop.
set(_sak_label_lists
    "product:_sak_labels_product"
    "release-tooling:_sak_labels_release_tooling"
    "tooling:_sak_labels_tooling"
    "cert:_sak_labels_cert"
    "tooling-extended:_sak_labels_tooling_extended"
    "mutation:_sak_labels_mutation"
    "coverage:_sak_labels_coverage"
    "tidy:_sak_labels_tidy"
    "cert-tooling:_sak_labels_cert_tooling"
    "fuzz-extended:_sak_labels_fuzz_extended"
    "live-ai:_sak_labels_live_ai"
    "web-runtime:_sak_labels_web_runtime")
# Product scripts and the per-row registrations of one native executable.
set(_sak_labels_product
    test_web_host_link_static_library_refused test_web_host_link_private_interface_refused
    test_web_host_link_other_runtime_refused test_web_host_link_accepted
    test_web_host_link_unused_program test_web_host_link_data_import
    test_shared_extension test_register_native_host
    test_sak_apfs_writer_cli test_sak_hfs_writer_cli test_release_binary_test_hooks
    test_program_version_resources
    test_single_instance_app test_plural_placeholders test_one_byte_format
    test_user_text_spelling test_button_label_layout_scaled
    test_button_label_layout_scaled125 test_app_theme_fields_scaled test_item_view_rows_scaled
    test_file_management_explorer_panel_footer_scaled test_wifi_manager_panel_icons_scaled
    test_ui_uniformity_scaled
    test_partition_manager_panel_icons_scaled
    test_partition_image_volume_lock_whole_disk
    test_partition_image_volume_lock_selected_partition
    test_partition_image_volume_lock_selected_mbr_unpinned_guid
    test_partition_image_volume_lock_offline_whole_disk
    test_partition_image_volume_lock_offline_selected_partition)
set(_sak_labels_release_tooling test_startup_budget test_windows_runtime_dependencies
    test_verify_authenticode_signatures test_sign_exe_signers test_accessibility_audit_runner
    test_check_release_asset_contract test_stage_chromium_notices test_stage_web_engine_runtime
    test_web_engine_process_check)
set(_sak_labels_tooling
    test_process_capture test_process_capture_windows_powershell test_assert_built_target
    test_run_ctest_no_dialogs test_check_ctest_error_mode test_check_program_imports
    test_check_branding test_check_branding_windows_powershell test_check_test_registration
    test_check_test_registration_windows_powershell
    test_pinned_download test_run_lizard_js_baseline
    test_cppcheck_qt_slot_classifier
    test_dialog_buttons_deferred
    test_moc_raw_strings test_supply_chain
    test_web_host_test_labels
    test_temp_folders_accepted test_temp_folders_unlisted_refused
    test_temp_folders_subdirectory_refused test_temp_folders_wrong_marker_refused
    test_temp_folders_tmp_temp_differ_refused test_temp_folders_modification_refused
    test_temp_folders_ceiling_refused
    test_temp_folders_unrequired_refused temp_leak_reset temp_leak_check test_temp_leak_tolerated
    test_web_bundle_manifest test_web_bundle_manifests_current test_generate_chromium_notices
    test_builtin_flow_manifest_current
    test_run_folder_retention test_run_folder_retention_windows_powershell
    test_developer_environment test_developer_environment_windows_powershell
    test_vcpkg_visual_studio test_scan_secrets_temp
    test_powershell_syntax_gate test_powershell_syntax_gate_windows_powershell
    test_bundle_smartmontools test_bundle_7zip test_defender_clean_status
    test_bundle_chat_ui test_check_vendor_source_patch
    test_check_no_raw_hardware_identifiers test_check_no_raw_hardware_identifiers_windows_powershell
    test_check_child_working_directory test_check_child_working_directory_windows_powershell
    test_check_label_colons test_check_label_colons_windows_powershell test_remove_label_colons
    test_repository_cleanup test_license_headers)
set(_sak_labels_cert test_apple_filesystem_capability_matrix
    test_partition_manager_code_digest test_partition_manager_row_evidence
    test_partition_manager_certification_status test_partition_manager_supplementary_wording
    test_partition_manager_matrix_generated test_partition_manager_rig_hyperv
    test_partition_manager_release_claims test_partition_manager_rig_pc_target
    test_partition_manager_rig_pc_target_jobs test_partition_manager_rig_pc_target_plans
    test_partition_manager_operation_proof_prepare
    test_partition_manager_rig_sign_in test_partition_manager_storage_helpers
    test_partition_manager_certification_chains
    test_partition_manager_client_exit_code test_partition_manager_client_exit_code_windows_powershell)
set(_sak_labels_tooling_extended
    test_process_capture_ownership test_process_capture_ownership_windows_powershell
    test_process_capture_deadline test_process_capture_deadline_windows_powershell
    test_process_capture_output test_process_capture_output_windows_powershell
    test_process_capture_stdin test_process_capture_stdin_windows_powershell
    test_process_capture_environment test_process_capture_environment_windows_powershell
    test_false_green_command_propagation test_false_green_command_propagation_windows_powershell
    test_stage_portable_release test_release_archive_recovery test_image_catalog_freshness
    test_bundle_smartmontools_rebundle test_defender_clean)
set(_sak_labels_mutation test_mutation_runner test_mutation_sweep)
set(_sak_labels_coverage test_coverage_runners test_coverage_runners_windows_powershell
    test_coverage_ledger)
set(_sak_labels_tidy test_run_clang_tidy test_clang_tidy_ratchet test_ratchet_history)
set(_sak_labels_cert_tooling
    test_source_fingerprint
    test_partition_manager_live_certifier test_partition_filesystem_probe_certifier
    test_file_management_live_certifier_gate
    test_new_partition_manager_automation_vm_security
    test_new_partition_manager_automation_vm_security_windows_powershell
    test_partition_manager_scan_settle test_partition_manager_scan_settle_windows_powershell)
# Suites that keep their own tier label (so that tier still runs them) and also carry `tooling`, so
# T2's anchored label filter selects them too. Each is a cheap static guard that only a T4 label
# held, so no T2 run or integration batch ever ran it:
#   test_partition_manager_scan_settle and its Windows PowerShell twin (cert-tooling): the volsnap
#   rule over scripts/ (every online scan settles before a disk can go). Script text and stand-ins
#   only, nothing touches a disk; about 8 s each.
#   test_coverage_runners and its Windows PowerShell twin (coverage): the coverage runners'
#   contracts, among them the LLVM response files that keep llvm-profdata's and llvm-cov's long
#   lists off the command line (D18). Script text and fake native tools only, no LLVM and nothing
#   elevated; about 26 s and 17 s (NF-DEBUG proof run 48090951129, drill batch 1's guards). In T2
#   the D18 fix is gated on every commit, and a proof kit drill on it has an unmutated T2 run to
#   read as its control (the kit reads none from its own batch guards).
set(_sak_labels_also_tooling
    test_partition_manager_scan_settle test_partition_manager_scan_settle_windows_powershell
    test_coverage_runners test_coverage_runners_windows_powershell)
# Fuzz suites are product tests that also carry `fuzz`. One measured over the 60-second T2 fuzz
# budget (about 127 s serially), so it runs in T4 under fuzz-extended instead of product.
set(_sak_labels_fuzz_extended test_fuzz_backup_codec)
# The capped live run of the model vendors (plan 6, D14): real vendors, real keys, real money.
# No tier runs it: T2's, T4's and the nightly's label filters are anchored lists that do not name
# live-ai, and scripts/run_ai_live_vendors.ps1 is its only runner.
set(_sak_labels_live_ai test_ai_live_vendors test_ai_compaction_eval_live)
# Page suites that need a loadable QtWebEngine and a desktop session (SAK_WEB_HOST only). No CI
# tier runs this label: W0 runs it on a test PC once a loadable runtime exists (W-S1), and W3 gives
# it a tier.
set(_sak_labels_web_runtime)
if(SAK_WEB_HOST)
    set(_sak_labels_web_runtime test_web_engine_loadable test_web_host_pages
        test_email_preview_pages test_email_preview_unavailable test_email_preview_loading
        test_web_host_app_folder test_web_host_elevated_sandbox test_flows_canvas_page
        test_ai_chat_pages test_ai_chat_pages_150 test_staged_web_host
        test_ai_chat_escape_probes test_ai_panel_web_mount)
endif()
# web-host-unit: an extra label beside the tier label (as fuzz is), for a suite whose web-host half
# T2 never runs. T2 builds with SAK_WEB_HOST off; the web job builds it on and runs
# -L "^(web-runtime|web-host-unit)$", so these run there in their ON form as well. They need no
# desktop session. scripts/check_web_host_test_labels.py (T2 static gates) fails for a suite it
# sees with a web-host half and neither label; the ones it cannot see are listed here by hand:
#   test_web_host_dll_layout: kWebHostBuilt reads the glue's imports, which only ON has.
#   test_program_integrity: pins sak_web_host.dll when the file exists, which only ON has (run
#     time, not seen by the gate).
#   test_ai_assistant_panel_tool_dispatch: AiAssistantPanel's chat mount (SAK_WEB_HOST_ENABLED).
#   test_main_window_help: MainWindow builds AiAssistantPanel and the Flows panel (two hops, not
#     seen by the gate).
#   test_email_inspector_panel: its preview goes through email_preview_view_adapter, the web view
#     ON and text OFF (two hops, not seen by the gate).
#   test_flows_panel: flow_web_canvas, the web canvas ON.
#   test_web_host_loading, test_web_host_loading_library: exist only ON and load no QtWebEngine.
set(_sak_labels_web_host_unit
    test_web_host_dll_layout test_program_integrity
    test_ai_assistant_panel_tool_dispatch test_main_window_help test_email_inspector_panel
    test_flows_panel)
if(SAK_WEB_HOST)
    list(APPEND _sak_labels_web_host_unit test_web_host_loading test_web_host_loading_library)
endif()

# RESOURCE_LOCK groups. Each names the shared resource that makes its members unsafe to overlap.
#   portable_data_root: every test executable lives in the one Release output directory, and
#     app_paths::dataRoot() is <exe dir>/data, so these share data/config/Utility.ini
#     (ConfigManager), data/config/ui_state.ini (PortableSettings), data/logs and
#     data/ai_sessions (writers measured by diffing that tree around each test run alone; the
#     panels read the config the writers reset). The staging, archive and startup-budget scripts
#     read that same tree. test_portable_data_lock fails for a test that reaches the two ini files
#     or the chat store's default root (data/ai_sessions) without this lock: test_organizer_panel, unlocked, built an explorer panel beside
#     test_file_management_explorer_panel and wrote back the favorites it had just reordered
#     (2026-11-29).
#   system_clipboard / desktop_session: the real Windows clipboard and interactive desktop.
#   image_scratch: SAK_TEST_IMAGE_SCRATCH_ROOT, where the core suite builds 17 GB sparse
#     images. It is the only consumer today; the lock names the owner for the next one.
set(_sak_lock_portable_data_root
    test_config_manager test_config_schema_versioning test_regex_pattern_library
    test_advanced_search_controller test_advanced_uninstall_controller
    test_ai_assistant_panel_tool_dispatch test_ai_chat_session_host test_app_action_service
    test_quick_action_controller
    test_image_flasher_panel test_network_diagnostic_controller test_partition_manager_panel
    test_running_work_exit_guard test_app_installation_panel test_window_input test_app_theme
    test_main_window_help test_main_window_surface test_ui_uniformity test_ui_uniformity_scaled
    test_single_instance_guard test_single_instance_app
    test_diagnostic_benchmark_panel test_advanced_uninstall_panel test_network_diagnostic_panel
    test_quick_action_panels test_file_management_explorer_panel
    test_file_management_explorer_panel_footer_scaled test_partition_manager_panel_icons_scaled
    test_startup_budget test_stage_portable_release test_release_archive_recovery
    test_browser_bridge_security test_app_paths_run_folder
    test_ai_app_action_family_ported_1 test_ai_app_action_family_ported_2
    test_ai_app_action_family_ported_3 test_ai_app_action_family_ported_4
    test_ai_app_action_family_ported_5
    test_organizer_panel test_accessibility_audit test_advanced_search_panel
    test_ai_question_deferral test_leftover_scanner test_ost_converter_widget
    test_app_theme_fields_scaled
    test_ai_device_code_sign_in test_ai_provider_gateway test_ai_gateway_tool_handler
    test_ai_session_questions test_ai_header_odr_canary test_ai_chat_web_view)
# The panel's web mount (registered only with the web host) builds the real panel, which reads
# the portable data folder, and writes its endpoint settings, a model list and a workflow, and
# restores them.
if(SAK_WEB_HOST)
    list(APPEND _sak_lock_portable_data_root test_ai_panel_web_mount)
endif()
set(_sak_lock_system_clipboard test_ai_transcript_view test_win32_mcp_server
    test_email_file_scanner_dialog)
set(_sak_lock_desktop_session test_win32_mcp_server test_follow_scroll_controller
    test_main_window_surface)
set(_sak_lock_image_scratch test_partition_manager_core)
# Timing-sensitive: wall-clock budgets, process deadlines, handle-growth soaks and child
# process sessions whose bounds a fully loaded machine can exceed. Each runs alone.
# The last two are machine-saturating rather than delicate: source_fingerprint drives real
# VS2022 configure/build fixtures and archive recovery zips and re-verifies the whole package.
# Alone they take about 110 s and 76 s; started together with the other heavy tests by a
# -j 8 run, both crossed their 180 s limits (2026-10-24). The limits stay; the overlap goes.
# test_dedicated_threads times how soon Windows' shared thread pool starts a job while its own
# spinners hold two cores; under a -j 4 T2 shard the neighbors' load made that time the test's,
# and it failed once on unchanged code (PR #3, 2026-11-10).
# test_stress_test_worker times 150 ms of below-normal work while its stress holds two cores
# against a bound from the same work just before; beside the rest of a -j 4 test shard it overran
# once on a change to neither it nor the worker, 3162 ms against 3096 ms (run 47747046684).
set(_sak_run_serial
    test_process_capture_deadline test_process_capture_deadline_windows_powershell
    test_startup_budget test_windows_process_job test_resource_soak
    test_ai_mcp_stdio_session test_ai_mcp_session_pool
    test_source_fingerprint test_release_archive_recovery test_dedicated_threads
    test_stress_test_worker)

# ============================================================================
# Test hardware guard
# ============================================================================
#
# Every native test binary ends itself if it tries to reach a real drive, scan Windows, change the
# network or run the application, unless the environment sets SAK_TEST_ALLOW_REAL_HARDWARE=1, which
# only the CI workflows do. See support/test_hardware_guard.h. Attached here, once, so a new test
# target has it without asking. The certifiers do not get it: they exist to reach a disposable
# disk, and they refuse to run without being pointed at one. test_uup_iso_build_live keeps it, with
# the one exception its opt-in turns on (allowImageFileDismForLiveUupBuild in the guard's header).
add_library(sak_test_hardware_guard OBJECT support/test_hardware_guard.cpp)
get_property(_sak_guard_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_sak_guard_target IN LISTS _sak_guard_targets)
    get_target_property(_sak_guard_type ${_sak_guard_target} TYPE)
    if(_sak_guard_type STREQUAL "EXECUTABLE" AND _sak_guard_target MATCHES "^test_")
        target_sources(${_sak_guard_target} PRIVATE $<TARGET_OBJECTS:sak_test_hardware_guard>)
    endif()
endforeach()

# Each test's temporary files go to a folder of its own in the build tree, never the person's
# %TEMP% (cmake/SakTestTempFolders.cmake). A QTemporaryDir that cannot remove its folder says
# nothing, and folders that unelevated test_uup_iso_builder runs could not remove stayed in a
# workstation's %TEMP% for weeks (2026-12-06); in the build tree, what a test leaves behind goes
# with its build. The label loop below sets TMP and TEMP for each test to SAK_TEST_TEMP_ROOT/NNN,
# NNN the test's place in the sorted list of registered tests: a short key rather than the test's
# name, because some tests count the characters of their temporary folder (test_uup_iso_builder
# pads a path to windows_image::kMaxMountPathChars from it and needs at most 72). On a hosted
# runner the default, build\tt\NNN in the workspace, is 47 characters, 8 more than the runner's own
# %TEMP%; a build tree deeper than that sets SAK_TEST_TEMP_ROOT to a shorter folder. Each folder is
# made here, with a _test.txt naming its test, so a build that is archived and unpacked elsewhere
# (the CI kit's base build) carries it. The steps in .github/workflows/ci.yml that start a test
# program themselves, elevated and outside ctest, keep the runner's TEMP.
# Every test also requires the temp_leak fixture, registered here: temp_leak_reset empties every
# folder before the first of them, and temp_leak_check fails after the last of them if any test
# left something in its folder, naming the test and the path (cmake/temp_leak.cmake). ctest adds
# both to any selection of tests, so a test that leaves files behind fails every run that includes
# it, a shard, a drill or one suite run by hand. When the top-level directory ends, configure fails
# if a test registered in any directory has no folder of its own, or does not require the fixture.
include(SakTestTempFolders)
set(SAK_TEST_TEMP_ROOT "${CMAKE_BINARY_DIR}/tt" CACHE PATH
    "Each test's TMP and TEMP folder is made here as <root>/NNN; keep it short")
file(TO_CMAKE_PATH "${SAK_TEST_TEMP_ROOT}" _sak_temp_root)
cmake_path(NORMAL_PATH _sak_temp_root)
string(REGEX REPLACE "([^:/])/+$" "\\1" _sak_temp_root "${_sak_temp_root}")
sak_use_test_temp_root("${_sak_temp_root}")
sak_add_temp_leak_tests("${_sak_temp_root}")

get_property(_sak_label_tests DIRECTORY PROPERTY TESTS)

# Every test has a time limit. ctest has none of its own here (no include(CTest), so no
# DART_TESTING_TIMEOUT), and a test that sets none waits as long as whatever it waits on: on the
# 9170b149 nightly (43277300774) test_sak_apfs_writer_cli and test_sak_hfs_writer_cli waited on a
# writer CLI that could not load zd.dll until the job's 330-minute limit ended the whole job; they
# were two of 283 tests with none. A test that sets none above gets this one: 300 s is 4.7 times
# the slowest of them in Release (test_file_explorer_archive_service, 64 s on a workstation) and,
# scaled below, 7 times the slowest under Debug + ASan (test_file_management_explorer_panel, 204 s on
# that nightly). A test that needs longer sets its own where it is added, as test_app_theme does.
# ctest 4.4.5 ends the test's whole process tree at its limit, a program the test started included
# (measured 2026-11-12 with a test whose child slept 90 s holding its output: ended at 8 s, its
# limit, and no process left).
set(SAK_TEST_DEFAULT_TIMEOUT 300)
foreach(_sak_test IN LISTS _sak_label_tests)
    get_test_property(${_sak_test} TIMEOUT _sak_timeout)
    if(NOT _sak_timeout)
        set_tests_properties(${_sak_test} PROPERTIES TIMEOUT ${SAK_TEST_DEFAULT_TIMEOUT})
    endif()
endforeach()

# Every TIMEOUT above was set against the Release build. Debug + AddressSanitizer runs the same
# suites several times slower: the first nightly (42913851120, 2026-11-10), set against T2 on the
# same code (42913774013), ran 51 suites of over 2 s 2-30 times slower (GUI suites 6-23 times, core
# suites 5-7), and three crossed their Release limits: test_partition_manager_core (200 s in
# Release, limit 600), test_partition_manager_panel (13 s, limit 120) and
# test_ai_assistant_panel_tool_dispatch (57 s, limit 300). The ASan job sets this scale
# (.github/workflows/nightly.yml); it is refused without ENABLE_ASAN, so every other build keeps
# the limits as written. The scale is 5: measured alone on a workstation, Release against Debug +
# ASan, test_partition_manager_panel went from 10.7 s to 174 s (16 times; limit 120),
# test_ai_assistant_panel_tool_dispatch from 37 s to 227 s (6 times; limit 300) and
# test_partition_manager_core from 128 s to 296 s (2.3 times; limit 600). The runner was 1.3-1.6
# times slower than the workstation in Release and runs them under -j 4; five times each limit
# leaves each at least about 1.8 times what it is estimated to need there.
# The clang-cl coverage tree (ENABLE_COVERAGE, scripts/build_coverage_tree.ps1) sets 3: its
# instrumented tests ran at -j 3 on testpc2 beside other builds (2026-11-16), and two of them,
# test_app_theme and test_fuzz_apfs_reader, overran their limits there while every Release run of
# them passes inside them. On testpc2 with its memory exhausted by nine lanes (2026-11-17) the
# fuzz suite overran three times its limit too, so that measurement used 5.
set(SAK_TEST_TIMEOUT_SCALE 1 CACHE STRING
    "Multiplies every test TIMEOUT; only the Debug + AddressSanitizer and coverage builds set it")
if(NOT SAK_TEST_TIMEOUT_SCALE MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "SAK_TEST_TIMEOUT_SCALE must be a positive whole number")
endif()
if(NOT SAK_TEST_TIMEOUT_SCALE EQUAL 1)
    if(NOT ENABLE_ASAN AND NOT ENABLE_COVERAGE)
        message(FATAL_ERROR
            "SAK_TEST_TIMEOUT_SCALE is for the AddressSanitizer and coverage builds only")
    endif()
    foreach(_sak_test IN LISTS _sak_label_tests)
        get_test_property(${_sak_test} TIMEOUT _sak_timeout)
        if(_sak_timeout)
            math(EXPR _sak_timeout "${_sak_timeout} * ${SAK_TEST_TIMEOUT_SCALE}")
            set_tests_properties(${_sak_test} PROPERTIES TIMEOUT ${_sak_timeout})
        endif()
    endforeach()
endif()
foreach(_sak_listed IN LISTS _sak_labels_also_tooling)
    if(NOT _sak_listed IN_LIST _sak_label_tests)
        message(FATAL_ERROR "_sak_labels_also_tooling names unregistered test ${_sak_listed}")
    endif()
endforeach()
foreach(_sak_pair IN LISTS _sak_label_lists)
    string(REPLACE ":" ";" _sak_pair_parts "${_sak_pair}")
    list(GET _sak_pair_parts 1 _sak_list_var)
    foreach(_sak_listed IN LISTS ${_sak_list_var})
        if(NOT _sak_listed IN_LIST _sak_label_tests)
            message(FATAL_ERROR "Label list ${_sak_list_var} names unregistered test ${_sak_listed}")
        endif()
    endforeach()
endforeach()
foreach(_sak_lock_list _sak_lock_portable_data_root _sak_lock_system_clipboard
        _sak_lock_desktop_session _sak_lock_image_scratch _sak_run_serial
        _sak_labels_web_host_unit)
    foreach(_sak_listed IN LISTS ${_sak_lock_list})
        if(NOT _sak_listed IN_LIST _sak_label_tests)
            message(FATAL_ERROR "${_sak_lock_list} names unregistered test ${_sak_listed}")
        endif()
    endforeach()
endforeach()
foreach(_sak_listed IN LISTS _sak_labels_web_host_unit)
    if(_sak_listed IN_LIST _sak_labels_web_runtime)
        message(FATAL_ERROR "${_sak_listed} is web-runtime already; web-host-unit adds nothing")
    endif()
endforeach()

# TMP and TEMP: each test's own folder under SAK_TEST_TEMP_ROOT (see there), keyed by its place in
# the sorted list of registered tests.
set(_sak_temp_ordered ${_sak_label_tests})
list(SORT _sak_temp_ordered)

set(_sak_offscreen_count 0)
foreach(_sak_test IN LISTS _sak_label_tests)
    set(_sak_test_label "")
    foreach(_sak_pair IN LISTS _sak_label_lists)
        string(REPLACE ":" ";" _sak_pair_parts "${_sak_pair}")
        list(GET _sak_pair_parts 0 _sak_candidate_label)
        list(GET _sak_pair_parts 1 _sak_list_var)
        if(_sak_test IN_LIST ${_sak_list_var})
            if(_sak_test_label)
                message(FATAL_ERROR "${_sak_test} is listed under two labels")
            endif()
            set(_sak_test_label "${_sak_candidate_label}")
        endif()
    endforeach()
    if(NOT _sak_test_label)
        if(NOT TARGET ${_sak_test})
            message(FATAL_ERROR
                    "${_sak_test} is not a native test target and has no label. Add it to the "
                    "label list for its tier in tests/CMakeLists.txt.")
        endif()
        set(_sak_test_label product)
    endif()
    set(_sak_test_labels "${_sak_test_label}")
    if(_sak_test IN_LIST _sak_labels_also_tooling)
        if(_sak_test_label MATCHES "^(product|release-tooling|tooling|cert)$")
            message(FATAL_ERROR "${_sak_test} is ${_sak_test_label}, a T2 label, already: "
                                "_sak_labels_also_tooling adds nothing")
        endif()
        list(APPEND _sak_test_labels tooling)
    endif()
    if(_sak_test MATCHES "^test_fuzz_")
        list(APPEND _sak_test_labels fuzz)
    endif()
    if(_sak_test IN_LIST _sak_labels_web_host_unit)
        list(APPEND _sak_test_labels web-host-unit)
    endif()
    set_property(TEST ${_sak_test} PROPERTY LABELS ${_sak_test_labels})

    foreach(_sak_lock portable_data_root system_clipboard desktop_session image_scratch)
        if(_sak_test IN_LIST _sak_lock_${_sak_lock})
            set_property(TEST ${_sak_test} APPEND PROPERTY RESOURCE_LOCK ${_sak_lock})
        endif()
    endforeach()
    if(_sak_test IN_LIST _sak_run_serial)
        set_property(TEST ${_sak_test} PROPERTY RUN_SERIAL TRUE)
    endif()

    # TMP and TEMP: this test's own folder under SAK_TEST_TEMP_ROOT (see there), and the
    # temp_leak fixture.
    list(FIND _sak_temp_ordered "${_sak_test}" _sak_temp_index)
    sak_give_test_temp_folder(${_sak_test} "${_sak_temp_root}" ${_sak_temp_index})

    # Native GUI suites run on the offscreen platform by default: no window reaches the
    # developer desktop and a parallel neighbor cannot steal focus from it. The real desktop
    # and clipboard tests keep the native platform, which is what they exist to exercise.
    if(TARGET ${_sak_test} AND _sak_test_label STREQUAL "product"
       AND NOT _sak_test IN_LIST _sak_lock_desktop_session
       AND NOT _sak_test IN_LIST _sak_lock_system_clipboard)
        get_target_property(_sak_test_links ${_sak_test} LINK_LIBRARIES)
        if("Qt6::Widgets" IN_LIST _sak_test_links OR "Qt6::Gui" IN_LIST _sak_test_links)
            get_test_property(${_sak_test} ENVIRONMENT _sak_test_env)
            if(NOT _sak_test_env MATCHES "QT_QPA_PLATFORM=")
                set_property(TEST ${_sak_test} APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
            endif()
            math(EXPR _sak_offscreen_count "${_sak_offscreen_count} + 1")
        endif()
    endif()
endforeach()
list(LENGTH _sak_label_tests _sak_label_test_count)
message(STATUS "Test labels: ${_sak_label_test_count} tests labeled; "
               "${_sak_offscreen_count} native GUI suites on the offscreen platform")

# ============================================================================
# Debug / sanitizer run environment
# ============================================================================
#
# Debug test binaries sit beside sak_utility in build/Debug (CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG at
# the top of this file), where its build already puts the bundled tools and the application the
# suites look for beside themselves. Until 2026-11-12 they ran from tests/Debug, and a step copied
# the tools and sak_utility.exe there (without it the first Debug + ASan nightly failed the
# built-in MCP cases with "Built-in MCP app is missing", 2026-11-10); the helper and
# sak_script_types.dll it did not copy.

# Release test binaries find their Qt DLLs because the packaging step stages
# them next to the executables. The Debug configuration has no such step, so a
# Debug test binary imports Qt6Cored.dll / Qt6Testd.dll and dies with
# STATUS_DLL_NOT_FOUND (0xC0000135) before main -- which looks like a crashing
# test rather than a missing runtime. That is exactly the failure mode that let
# the dead ASan gate hide, so it is fixed here rather than documented as a
# developer setup step.
#
# ENVIRONMENT_MODIFICATION prepends rather than replaces, so the rest of PATH
# survives. Applied to every registered test in this directory, so a new test
# target inherits it automatically and cannot regress.
get_target_property(_sak_qt_core_location Qt6::Core LOCATION)
if(_sak_qt_core_location)
    get_filename_component(_sak_qt_bin_dir "${_sak_qt_core_location}" DIRECTORY)

    # The vcpkg bin directory is needed for the SAME reason, and only became
    # needed when the build moved to the dynamic x64-windows triplet: zlib1,
    # bz2 and liblzma are now DLLs rather than static libraries. sak_utility
    # gets them staged beside it by a POST_BUILD step, but test executables
    # live in a different directory and had no such step, so every test would
    # have died with STATUS_DLL_NOT_FOUND. Staged here so the fix covers all
    # tests at once instead of per target.
    #
    # vcpkg keeps Debug's own DLLs (zd.dll, bz2d.dll) under debug/bin, and a Debug binary imports
    # those names, so each configuration needs its own directory.
    set(_sak_test_path_dirs "${_sak_qt_bin_dir}")
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        set(_sak_vcpkg_root "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        if(EXISTS "${_sak_vcpkg_root}/bin")
            list(APPEND _sak_test_path_dirs "${_sak_vcpkg_root}/$<$<CONFIG:Debug>:debug/>bin")
        endif()
    endif()

    get_property(_sak_registered_tests DIRECTORY PROPERTY TESTS)
    foreach(_sak_test IN LISTS _sak_registered_tests)
        foreach(_sak_path_dir IN LISTS _sak_test_path_dirs)
            set_property(TEST ${_sak_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION
                         "PATH=path_list_prepend:${_sak_path_dir}")
        endforeach()
    endforeach()
    list(LENGTH _sak_registered_tests _sak_test_count)
    message(STATUS "Test PATH staging: ${_sak_test_count} tests get ${_sak_test_path_dirs}")
else()
    message(FATAL_ERROR
            "Could not resolve the Qt6::Core location, so test binaries would "
            "not find their Qt DLLs. Refusing to configure a test suite that "
            "cannot run.")
endif()

# Last, after every add_test: a test registered without a time limit is refused, whichever line of
# this file adds it (the default above reaches only the tests added before it). See
# SAK_TEST_DEFAULT_TIMEOUT for why.
get_property(_sak_timed_tests DIRECTORY PROPERTY TESTS)
set(_sak_untimed_tests "")
foreach(_sak_test IN LISTS _sak_timed_tests)
    get_test_property(${_sak_test} TIMEOUT _sak_timeout)
    if(NOT _sak_timeout OR _sak_timeout LESS_EQUAL 0)
        list(APPEND _sak_untimed_tests ${_sak_test})
    endif()
endforeach()
if(_sak_untimed_tests)
    list(JOIN _sak_untimed_tests ", " _sak_untimed_text)
    message(FATAL_ERROR "These tests have no TIMEOUT, so a hang would wait out the whole CI job: "
                        "${_sak_untimed_text}")
endif()
