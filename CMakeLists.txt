# Copyright (c) 2025 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

cmake_minimum_required(VERSION 3.28 FATAL_ERROR)

# Load persistent build configuration (vcpkg, Qt, static runtime) - optional for CI
set(SAK_BUILD_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/cmake/SAK_BuildConfig.cmake")
if(EXISTS "${SAK_BUILD_CONFIG}")
    include("${SAK_BUILD_CONFIG}")
    message(STATUS "Loaded build configuration from ${SAK_BUILD_CONFIG}")
else()
    message(STATUS "No build configuration found - using environment/command-line settings")
    # Default to dynamic CRT when no build config is present (CI environments)
    if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" CACHE STRING "MSVC runtime library")
    endif()
endif()

# vcpkg's manifest install runs inside project(), with a compiler of vcpkg's own choosing: give it
# the Visual Studio this build compiles with first, and check afterwards that it used it
# (cmake/SakVcpkgVisualStudio.cmake).
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/SakVcpkgVisualStudio.cmake")
sak_pin_vcpkg_visual_studio()

# Project definition
project(SAK_Utility
    VERSION 0.10.0
    DESCRIPTION "Swiss Army Knife Utility - PC technician's toolkit for Windows migration and maintenance"
    LANGUAGES C CXX
)# C++23 Standard - Strict compliance required

sak_check_vcpkg_visual_studio()

if(NOT WIN32)
    message(FATAL_ERROR
        "S.A.K. Utility is a Windows 10/11 x64 application. macOS hosts are external "
        "APFS/HFS validation rigs, not application build targets.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Platform defines (apply to all targets)
add_compile_definitions(
    WIN32_LEAN_AND_MEAN  # Exclude rarely-used Windows headers
    NOMINMAX             # Prevent Windows min/max macro conflicts
)

# Export compile commands for IDE integration
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Build type default
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "RelWithDebInfo" "MinSizeRel")
endif()

# Module path for custom CMake modules
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Suppress optional Vulkan header discovery (not required for this app)
set(CMAKE_DISABLE_FIND_PACKAGE_WrapVulkanHeaders TRUE)

# ============================================================================
# Compiler Configuration - STRICT STANDARDS
# ============================================================================

# MSVC Compiler Flags
if(MSVC)
    # Static Runtime Linking - Embed MSVC runtime (fixes MSVCP140.DLL, VCRUNTIME140.DLL, VCRUNTIME140_1.DLL errors)
    # NOTE: CMAKE_MSVC_RUNTIME_LIBRARY is now set in cmake/SAK_BuildConfig.cmake

    # Warning Level 4, Warnings as Errors, Strict Conformance
    add_compile_options(
        "$<$<NOT:$<IN_LIST:$<TARGET_PROPERTY:NAME>,sak_lzfse;sak_monocypher>>:/W4>" # Strict except vendored /w targets
        /WX                 # Treat warnings as errors
        /permissive-        # Strict C++ conformance
        /Zc:__cplusplus     # Enable correct __cplusplus macro
        /sdl                # Security Development Lifecycle checks
        /Zc:inline          # Remove unreferenced COMDAT
        /utf-8              # UTF-8 source and execution charset
        /external:W0        # Disable warnings for external headers
        # Static runtime is set via CMAKE_MSVC_RUNTIME_LIBRARY in cmake/SAK_BuildConfig.cmake
    )

    # MSVC driver options clang-cl does not implement. MSVC is true for both drivers, so the
    # compiler-id check is required; passing these globally makes clang-cl's /WX coverage build
    # fail with unused-command-line-argument before compiling source.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        add_compile_options(
            /MP                        # Multi-processor compilation
            /Zc:preprocessor           # Conforming preprocessor
            /external:anglebrackets    # Treat <> includes as external
        )
    endif()

    # Config-specific flags. Use generator expressions so Visual Studio
    # multi-config builds do not leak Release optimization flags into Debug.
    add_compile_options(
        $<$<CONFIG:Release>:/O2>
        $<$<CONFIG:Release>:/Ob2>
        $<$<CONFIG:Release>:/Oi>
        $<$<CONFIG:Release>:/Ot>
        $<$<CONFIG:Release>:/GL>
        $<$<CONFIG:Debug>:/Od>
        $<$<CONFIG:Debug>:/Zi>
        $<$<CONFIG:Debug>:/RTC1>
    )
    add_link_options(
        $<$<CONFIG:Release>:/LTCG>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )

    # Security features
    add_compile_options(/guard:cf)  # Control Flow Guard
    add_link_options(/guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA)

# Qt's msvc2022_64 build and the MSVC runtime this project links need the MSVC ABI: MSVC, or
# clang-cl, which takes the branch above. A GNU-style driver (GCC, MinGW or plain clang) cannot
# link against them, so it is refused rather than given flags no build has ever used.
else()
    message(FATAL_ERROR "S.A.K. Utility builds with MSVC or clang-cl, not ${CMAKE_CXX_COMPILER_ID} "
                        "with a GNU-style driver.")
endif()

# ============================================================================
# Sanitizers -- Strictest Settings for Debug and Testing
# ============================================================================
#
# MSVC and clang-cl: ASan (/fsanitize=address) for the Debug configuration.
#
# Runtime env vars (set before running the executable):
#   ASAN_OPTIONS=strict_string_checks=1:detect_stack_use_after_return=1:check_initialization_order=1:strict_init_order=1:detect_odr_violation=2:halt_on_error=1
# ============================================================================

option(ENABLE_ASAN "Enable Address Sanitizer (Debug builds)" ON)

# ============================================================================
# BRANCH COVERAGE (R5-G14-16b)
# ============================================================================
# OpenCppCoverage (the retired scripts/run_coverage.ps1) measured LINE coverage only, which
# cannot see an untaken arm that shares a line with a taken one. That blind spot
# is not theoretical: include/sak/mbox_transfer_decoder.h measures 100% LINE
# covered while four of its branches were never executed by the suite -- the
# bare-LF soft break, the hex pair's short-circuited second conjunct, and a
# whitespace arm of the base64 unwrap. Each was a real hole, found by hand.
#
# Source-based instrumentation reports those directly. It needs clang-cl (MSVC
# has no equivalent), so this is opt-in and OFF by default; configure a separate
# build tree with -T ClangCL -DENABLE_COVERAGE=ON and drive it with
# scripts/run_branch_coverage.ps1.
option(ENABLE_COVERAGE "Enable source-based branch coverage (clang-cl only)" OFF)

set(SAK_COVERAGE_STATE "OFF")
if(ENABLE_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # Silently building uninstrumented binaries would produce an empty report
        # that reads as "no uncovered branches" -- the worst possible failure for
        # a coverage gate. Refuse instead.
        message(FATAL_ERROR
            "ENABLE_COVERAGE=ON requires clang-cl: MSVC emits no source-based coverage "
            "mapping, so the build would produce uninstrumented binaries and an empty "
            "report that reads as full coverage. Configure the coverage tree with "
            "-T ClangCL, or leave ENABLE_COVERAGE=OFF.")
    endif()
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
    add_link_options(-fprofile-instr-generate)
    set(SAK_COVERAGE_STATE "ENABLED (source-based, all configurations)")
    message(STATUS "Branch coverage:    ${SAK_COVERAGE_STATE}")
endif()

# Effective state, reported in the configuration summary below. The option
# values are requests; these say what the build will actually instrument.
set(SAK_ASAN_STATE "OFF")

# The sanitizer flags MUST be selected per-configuration with a generator
# expression, never behind "if(CMAKE_BUILD_TYPE STREQUAL Debug)".
#
# This project is generated with "Visual Studio 17 2022", a MULTI-CONFIG
# generator: CMAKE_BUILD_TYPE is empty there and the configuration is chosen at
# build time by --config. The old guard therefore never fired, and
# /fsanitize=address was never applied to a single translation unit even though
# CMakeCache reported ENABLE_ASAN:BOOL=ON. Verified before the fix: 0 of 246
# generated .vcxproj files carried /fsanitize. A gate that reports healthy while
# analyzing nothing is worse than an absent one.
#
# $<CONFIG:Debug> is evaluated per configuration, so this is correct under both
# multi-config and single-config generators. Release is unaffected.
if(MSVC)
    # MSVC Address Sanitizer - strictest configuration
    if(ENABLE_ASAN)
        add_compile_options($<$<CONFIG:Debug>:/fsanitize=address>)
        # /Zi for full debug info with ASan stack traces
        add_compile_options($<$<CONFIG:Debug>:/Zi>)
        # MSVC ASan is incompatible with incremental linking, so turn it off
        # for Debug only. Note that /RTC1 (CMake's Debug default, emitted as
        # BasicRuntimeChecks=EnableFastChecks) is NOT stripped: it was tested
        # against MSVC 14.44 and the two coexist, so removing it would be a
        # change made on an assumption rather than on evidence.
        add_link_options($<$<CONFIG:Debug>:/INCREMENTAL:NO>)
        # An ASan-instrumented binary loads clang_rt.asan_dynamic at startup.
        # Without it on the search path every Debug executable dies with
        # STATUS_DLL_NOT_FOUND (0xC0000135) BEFORE main, which looks like a
        # broken test rather than a missing runtime. Resolve it from the
        # compiler's own directory (it ships beside cl.exe) and fail closed
        # if it is not there, instead of producing binaries that cannot run.
        get_filename_component(SAK_MSVC_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(SAK_ASAN_RUNTIME
            "${SAK_MSVC_BIN_DIR}/clang_rt.asan_dynamic-x86_64.dll")
        if(NOT EXISTS "${SAK_ASAN_RUNTIME}")
            message(FATAL_ERROR
                "ENABLE_ASAN is ON but the ASan runtime was not found at "
                "${SAK_ASAN_RUNTIME}. Install the 'C++ AddressSanitizer' "
                "component of the Visual Studio installer, or configure with "
                "-DENABLE_ASAN=OFF.")
        endif()
        set(SAK_ASAN_STATE "ENABLED for the Debug configuration")
        message(STATUS "Address Sanitizer:  ${SAK_ASAN_STATE}")
        message(STATUS "ASan runtime:       ${SAK_ASAN_RUNTIME}")
        # Stage it beside the Debug output root at configure time (the tests sit
        # there too), so every Debug executable finds it without depending on
        # the developer's PATH. An instrumented binary that cannot load this DLL
        # dies with STATUS_DLL_NOT_FOUND before main, which reads as a broken
        # test rather than a missing runtime -- measured, not assumed. The Debug
        # program manifest pins it (sak_write_program_manifest's DEBUG_FILES).
        file(COPY "${SAK_ASAN_RUNTIME}" DESTINATION "${CMAKE_BINARY_DIR}/Debug")
    endif()
endif()

# ============================================================================
# Dependencies
# ============================================================================

# Qt6 - Required. CorePrivate provides QZipReader/QZipWriter for the explorer
# zip compress/extract (no third-party archive library is vendored); WidgetsPrivate the
# main tab strip's scroll offset (src/gui/whole_tabs_tab_bar.cpp).
# Qt warns that private headers tie the build to one Qt version. The package ships the Qt it
# was built with, and WindowsProcessJob refuses a runtime qVersion() that differs from
# QT_VERSION_STR, so the warning says nothing this build does not already enforce.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 6.11 REQUIRED COMPONENTS
    Core
    CorePrivate
    Widgets
    WidgetsPrivate
    Concurrent
    Network
    Xml
)

# Threads - Standard library threading
find_package(Threads REQUIRED)

# Compression libraries for image decompression
find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)
find_package(LibLZMA REQUIRED)

# ----------------------------------------------------------------------------
# C runtime coherence - fail configure, never suppress.
#
# Linking static-CRT (/MT) libraries into a dynamic-CRT (/MD) image puts two C
# runtimes in one process: two heaps, two copies of stdio, locale and errno
# state. Freeing in one what the other allocated corrupts the heap. MSVC reports
# it as LNK4098 and then resolves duplicate CRT symbols to whichever library the
# linker saw first, so the behavior is not determined by anything in the source.
#
# This project shipped that mismatch. vcpkg was pinned to x64-windows-static
# (static CRT) while CMAKE_MSVC_RUNTIME_LIBRARY resolved to the dynamic CRT,
# because the file that selected a static runtime, cmake/SAK_BuildConfig.cmake,
# is gitignored and absent from every checkout including CI - so the "fallback"
# was in fact the only path anyone ever took. The conflict was then hidden by
# /NODEFAULTLIB suppressions rather than resolved.
#
# Qt fixes which side is correct: the msvc2022_64 Qt binaries are built against
# the dynamic CRT, so a Qt application must use the dynamic CRT too. That makes
# x64-windows-static-md (static libraries, dynamic CRT) the coherent triplet: it
# keeps the single-file linking of static libs without a second runtime.
# ----------------------------------------------------------------------------
if(MSVC)
    string(FIND "${CMAKE_MSVC_RUNTIME_LIBRARY}" "DLL" _sak_app_crt_dll)
    if(_sak_app_crt_dll EQUAL -1)
        set(_sak_app_crt "static")
    else()
        set(_sak_app_crt "dynamic")
    endif()

    get_target_property(_sak_qt_core_type Qt6::Core TYPE)
    if(_sak_qt_core_type STREQUAL "SHARED_LIBRARY" AND NOT _sak_app_crt STREQUAL "dynamic")
        message(FATAL_ERROR
            "CRT mismatch: Qt6::Core is a shared library built against the dynamic CRT, "
            "but CMAKE_MSVC_RUNTIME_LIBRARY is '${CMAKE_MSVC_RUNTIME_LIBRARY}' (static CRT). "
            "A Qt application must use the same runtime as the Qt binaries it loads. "
            "Set CMAKE_MSVC_RUNTIME_LIBRARY to MultiThreaded$<$<CONFIG:Debug>:Debug>DLL, or "
            "build against a static Qt.")
    endif()

    set(_sak_vcpkg_crt "not-used")
    if(DEFINED VCPKG_TARGET_TRIPLET)
        # Triplet CRT: a name ending in -static uses the static CRT. Plain
        # dynamic triplets and -static-md (static libs, dynamic CRT) do not.
        if("${VCPKG_TARGET_TRIPLET}" MATCHES "-static$")
            set(_sak_vcpkg_crt "static")
        else()
            set(_sak_vcpkg_crt "dynamic")
        endif()
        if(NOT _sak_app_crt STREQUAL _sak_vcpkg_crt)
            message(FATAL_ERROR
                "CRT mismatch: this project compiles against the ${_sak_app_crt} CRT "
                "(CMAKE_MSVC_RUNTIME_LIBRARY='${CMAKE_MSVC_RUNTIME_LIBRARY}') while vcpkg "
                "triplet '${VCPKG_TARGET_TRIPLET}' supplies libraries built against the "
                "${_sak_vcpkg_crt} CRT. Two C runtimes in one image is a heap-corruption "
                "hazard, not a warning to silence. Use -DVCPKG_TARGET_TRIPLET=x64-windows-static-md "
                "so the static vcpkg libraries use the same dynamic CRT as this project and Qt. "
                "Do NOT resolve this with /NODEFAULTLIB.")
        endif()
    endif()
    # Checking the triplet VARIABLE is not enough, and that was proven the hard
    # way: after switching VCPKG_TARGET_TRIPLET to x64-windows the check above
    # reported "dynamic / dynamic" while the linker still emitted LNK4098. CMake
    # caches the resolved library paths (ZLIB_LIBRARY_RELEASE and friends) as
    # absolute FILEPATHs, and changing the triplet does not re-resolve them, so
    # the build was still linking C:/vcpkg/installed/x64-windows-static/...
    #
    # A gate that reports healthy while the thing it guards is broken is the
    # exact failure this whole section exists to stop, so verify what is actually
    # going to be LINKED, not what was asked for.
    if(DEFINED VCPKG_TARGET_TRIPLET)
        foreach(_sak_lib_var
                ZLIB_LIBRARY_RELEASE ZLIB_LIBRARY_DEBUG
                BZIP2_LIBRARY_RELEASE BZIP2_LIBRARY_DEBUG
                LIBLZMA_LIBRARY_RELEASE LIBLZMA_LIBRARY_DEBUG)
            if(${_sak_lib_var} AND NOT "${${_sak_lib_var}}" MATCHES "/${VCPKG_TARGET_TRIPLET}/")
                message(FATAL_ERROR
                    "Stale resolved dependency: ${_sak_lib_var} is '${${_sak_lib_var}}', which is "
                    "not under the selected triplet '${VCPKG_TARGET_TRIPLET}'. CMake caches these "
                    "as absolute paths, so changing the triplet alone does NOT re-resolve them and "
                    "the build would keep linking the old libraries - including their CRT. Delete "
                    "the build directory (or at least CMakeCache.txt) and configure again.")
            endif()
        endforeach()
    endif()

    message(STATUS "CRT: ${_sak_app_crt} (app), ${_sak_vcpkg_crt} (vcpkg ${VCPKG_TARGET_TRIPLET})")
endif()

# Windows libraries: Registry access, WMI, DXGI, performance counters,
# networking (IP Helper, Winsock, DNS, WLAN, NetBIOS), COM (Firewall).
set(PLATFORM_LIBS advapi32 crypt32 shell32 user32 dxgi pdh
    iphlpapi ws2_32 dnsapi wlanapi netapi32 ole32 oleaut32 dbghelp wintrust imagehlp psapi)

# ============================================================================
# Project Configuration
# ============================================================================


option(SAK_ENABLE_AI_ASSISTANT "Build the AI Assistant panel" ON)

# Version header generation
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/include/sak/version.h"
    @ONLY
)

# Include directories
include_directories(
    ${CMAKE_CURRENT_BINARY_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# ============================================================================
# Source Files
# ============================================================================

# Foundation: logging, paths, process execution and containment, elevation queries, hashing and
# the worker thread base. Qt Core only, and used by almost every other unit, which is why it is
# its own library: the writer CLIs, the elevated helper and the narrowest tests link it without
# pulling in anything above it.
set(SAK_FOUNDATION_SOURCES
    src/core/logger.cpp
    src/core/log_file_sink.cpp
    src/core/app_paths.cpp
    src/core/no_follow_fs.cpp
    src/core/run_virtual_disks.cpp
    src/core/program_integrity.cpp
    src/core/path_utils.cpp
    src/core/file_hash.cpp
    src/core/media_read_back.cpp
    src/core/process_runner.cpp
    src/core/desktop_shell.cpp
    src/core/contained_process_quarantine.cpp
    src/core/elevation_manager.cpp
    src/core/bundled_tools_manager.cpp
    src/core/user_profile_types.cpp
    src/threading/worker_base.cpp
    src/threading/thread_custody.cpp
    src/threading/hosted_job_thread.cpp
    src/threading/dedicated_threads.cpp
    include/sak/logger.h
    include/sak/log_file_sink.h
    include/sak/app_paths.h
    include/sak/no_follow_fs.h
    include/sak/own_file_entry.h
    include/sak/program_integrity.h
    include/sak/path_utils.h
    include/sak/secure_memory.h
    include/sak/file_hash.h
    include/sak/media_read_back.h
    include/sak/process_runner.h
    include/sak/desktop_shell.h
    include/sak/process_runner_containment.h
    include/sak/windows_process_job.h
    include/sak/contained_process_quarantine.h
    include/sak/elevation_manager.h
    include/sak/bundled_tools_manager.h
    include/sak/user_profile_types.h
    include/sak/worker_base.h
    include/sak/thread_custody.h
    include/sak/hosted_job_thread.h
    include/sak/dedicated_threads.h
)

# Filesystem drivers (APFS, HFS+, ext), raw device and image I/O, the filesystem detector, and the
# stream decompressors. Qt Core plus the codec libraries, so the two writer CLIs that ship beside
# the app link the same drivers the app runs and nothing above them. The Partition Manager's
# planner, executor and controller use ProcessRunner, Qt Concurrent and the elevation broker, and
# the controller carries the panel test hooks, so they stay in sak_core.
set(SAK_PARTITION_FS_SOURCES
    src/core/apfs_crypto.cpp
    src/core/apfs_keybag.cpp
    src/core/bounded_inflate.cpp
    src/core/partition_apfs_file_system_reader.cpp
    src/core/partition_apfs_import.cpp
    src/core/partition_apfs_writer.cpp
    src/core/partition_ext_file_system_reader.cpp
    src/core/partition_hfs_file_system_reader.cpp
    src/core/partition_hfs_file_system_writer.cpp
    src/core/partition_raw_device_io.cpp
    src/core/partition_file_system_detector.cpp
    src/core/streaming_decompressor.cpp
    src/core/gzip_decompressor.cpp
    src/core/bzip2_decompressor.cpp
    src/core/xz_decompressor.cpp
    src/core/decompressor_factory.cpp
    include/sak/apfs_crypto.h
    include/sak/apfs_keybag.h
    include/sak/bounded_inflate.h
    include/sak/partition_apfs_file_system_reader.h
    include/sak/partition_apfs_import.h
    include/sak/partition_apfs_writer.h
    include/sak/partition_ext_file_system_reader.h
    include/sak/partition_hfs_file_system_reader.h
    include/sak/partition_hfs_internal.h
    include/sak/partition_raw_device_io.h
    include/sak/partition_file_system_detector.h
    include/sak/streaming_decompressor.h
    include/sak/gzip_decompressor.h
    include/sak/bzip2_decompressor.h
    include/sak/xz_decompressor.h
    include/sak/decompressor_factory.h
)

# Core: the headless product logic every feature runs -- scanners, workers, controllers, the
# Partition Manager pipeline, email, deployment, network diagnostics, the app-action surface and
# the quick actions. No Qt Widgets: what a panel shows is in sak_gui, what it does is here.
# The scripts Partition Manager hands to an elevated PowerShell for Migrate OS and boot repair are real
# files, so the syntax gate reads them, and they reach the program compiled in.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text_files.cmake")
set(SAK_PARTITION_SCRIPTS_CPP "${CMAKE_CURRENT_BINARY_DIR}/generated/partition_scripts_embedded.cpp")
sak_embed_text_files("${SAK_PARTITION_SCRIPTS_CPP}" sak::embedded_partition_scripts
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/os_migration.ps1" kOsMigrationPs1
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/target_boot_files.ps1" kTargetBootFilesPs1
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/attached_boot_repair.ps1" kAttachedBootRepairPs1
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/dynamic_disks.ps1" kDynamicDisksPs1
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/nvme_sanitize.ps1" kNvmeSanitizePs1
)

set(SAK_CORE_SOURCES
    src/core/crash_reporter.cpp
    src/core/file_scanner.cpp
    src/core/config_manager.cpp
    src/core/input_validator.cpp
    src/core/encryption.cpp
    src/core/backup_file_codec.cpp
    src/core/keep_awake.cpp
    src/core/app_scanner.cpp
    src/core/chocolatey_manager.cpp
    src/core/vulnerability_scanner.cpp
    src/core/package_matcher.cpp
    src/core/migration_report.cpp
    src/core/app_installation_worker.cpp
    src/core/app_installation_busy.cpp
    src/core/smart_file_filter.cpp
    src/core/windows_user_scanner.cpp
    src/core/profile_folder_listing.cpp
    src/core/permission_manager.cpp
    src/core/user_profile_backup_worker.cpp
    src/core/user_profile_restore_worker.cpp
    src/core/user_profile_restore_selection.cpp
    src/core/app_data_sources.cpp
    src/core/drive_scanner.cpp
    src/core/image_source.cpp
    src/core/iso_analyzer.cpp
    src/core/flash_coordinator.cpp
    src/core/uup_dump_api.cpp
    src/core/uup_iso_builder.cpp
    src/core/windows_iso_downloader.cpp
    src/core/linux_iso_downloader.cpp
    src/core/checksum_file.cpp
    src/core/image_catalog.cpp
    src/core/image_discovery.cpp
    src/core/image_download_pipeline.cpp
    src/core/image_flash_rules.cpp
    src/core/target_disk_guard.cpp
    src/core/ventoy_drive_writer.cpp
    src/core/windows_image_servicer.cpp
    src/core/image_download_transfer.cpp
    src/core/image_fetcher.cpp
    src/core/image_release_resolver.cpp
    src/core/openpgp_keys.cpp
    src/core/openpgp_packets.cpp
    src/core/openpgp_verify.cpp
    src/core/rsa_signature.cpp
    src/core/zip_member_extractor.cpp
    src/core/windows_usb_creator.cpp
    src/core/windows_usb_creator_extract.cpp
    src/core/drive_unmounter.cpp
    src/core/quick_action.cpp
    src/core/quick_action_controller.cpp
    src/core/running_operations.cpp
    src/core/app_action_registry.cpp
    src/core/app_action_bridge.cpp
    src/core/app_action_service.cpp
    src/core/app_readonly_actions.cpp
    src/core/app_mutating_actions.cpp
    include/sak/app_action_service.h
    src/core/hardware_inventory_scanner.cpp
    src/core/smart_disk_analyzer.cpp
    src/core/cpu_benchmark_worker.cpp
    src/core/disk_benchmark_worker.cpp
    src/core/memory_benchmark_worker.cpp
    src/core/stress_test_worker.cpp
    src/core/thermal_monitor.cpp
    src/core/diagnostic_report_generator.cpp
    src/core/diagnostic_controller.cpp
    src/core/file_recovery_engine.cpp
    src/core/file_explorer_types.cpp
    src/core/file_explorer_layout_metrics.cpp
    src/core/file_explorer_grouping.cpp
    src/core/file_explorer_group_proxy_model.cpp
    src/core/file_explorer_properties_calc.cpp
    src/core/file_explorer_storage_history.cpp
    src/core/file_explorer_status_center.cpp
    src/core/file_explorer_transfer_worker.cpp
    src/core/file_explorer_archive_worker.cpp
    src/core/file_explorer_item_model.cpp
    src/core/file_explorer_sort_filter_model.cpp
    src/core/file_explorer_command_registry.cpp
    src/core/file_explorer_session_store.cpp
    src/core/file_explorer_tag_store.cpp
    src/core/file_explorer_archive_service.cpp
    include/sak/file_explorer_archive_service.h
    src/core/file_management_file_system.cpp
    src/core/partition_manager_types.cpp
    src/core/partition_file_system_registry.cpp
    src/core/partition_file_system_tool_manifest.cpp
    src/core/partition_file_system_tool_runner.cpp
    src/core/storage_inventory_worker.cpp
    src/core/partition_safety_validator.cpp
    src/core/partition_script_builder.cpp
    src/core/volume_check_outcome.cpp
    include/sak/volume_check_outcome.h
    src/core/partition_operation_planner.cpp
    src/core/partition_operation_requests.cpp
    src/core/partition_os_migration.cpp
    src/core/partition_os_migration_script.cpp
    ${SAK_PARTITION_SCRIPTS_CPP}
    src/core/partition_operation_queue.cpp
    src/core/partition_executor.cpp
    src/core/windows_continued_work.cpp
    src/core/partition_stop_cleanup.cpp
    src/core/partition_manager_controller.cpp
    src/core/partition_report_generator.cpp
    include/sak/crash_reporter.h
    include/sak/file_scanner.h
    include/sak/input_validator.h
    include/sak/encryption.h
    include/sak/keep_awake.h
    include/sak/elevation_gate.h
    include/sak/elevated_pipe_protocol.h
    include/sak/elevation_broker.h
    src/core/elevation_broker.cpp
    include/sak/elevated_pipe_server.h
    src/core/elevated_pipe_server.cpp
    include/sak/elevated_task_dispatcher.h
    src/core/elevated_task_dispatcher.cpp
    include/sak/error_codes.h
    include/sak/aligned_buffer.h
    include/sak/format_utils.h
    include/sak/accessible_name_rule.h
    include/sak/widget_helpers.h
    include/sak/config_manager.h
    include/sak/app_scanner.h
    include/sak/drive_scanner.h
    include/sak/image_source.h
    include/sak/iso_analyzer.h
    include/sak/flash_coordinator.h
    include/sak/uup_dump_api.h
    include/sak/uup_iso_builder.h
    include/sak/windows_iso_downloader.h
    include/sak/linux_iso_downloader.h
    include/sak/checksum_file.h
    include/sak/image_catalog.h
    include/sak/image_download_pipeline.h
    include/sak/image_flash_rules.h
    include/sak/target_disk_guard.h
    include/sak/ventoy_drive_writer.h
    include/sak/windows_image_servicer.h
    include/sak/image_release_resolver.h
    include/sak/openpgp.h
    include/sak/openpgp_packets.h
    include/sak/rsa_signature.h
    include/sak/zip_member_extractor.h
    include/sak/windows_usb_creator.h
    include/sak/drive_unmounter.h
    include/sak/chocolatey_manager.h
    include/sak/vulnerability_scanner.h
    include/sak/package_matcher.h
    include/sak/migration_report.h
    include/sak/app_installation_worker.h
    include/sak/user_profile_progress.h
    include/sak/smart_file_filter.h
    include/sak/windows_user_scanner.h
    include/sak/profile_folder_listing.h
    include/sak/permission_manager.h
    include/sak/user_profile_backup_worker.h
    include/sak/user_profile_restore_worker.h
    include/sak/diagnostic_types.h
    include/sak/hardware_inventory_scanner.h
    include/sak/smart_disk_analyzer.h
    include/sak/cpu_benchmark_worker.h
    include/sak/disk_benchmark_worker.h
    include/sak/memory_benchmark_worker.h
    include/sak/stress_test_worker.h
    include/sak/thermal_monitor.h
    include/sak/diagnostic_report_generator.h
    include/sak/diagnostic_controller.h
    include/sak/file_recovery_engine.h
    include/sak/file_explorer_types.h
    include/sak/file_explorer_layout_metrics.h
    include/sak/file_explorer_grouping.h
    include/sak/file_explorer_group_proxy_model.h
    include/sak/file_explorer_properties_calc.h
    include/sak/file_explorer_storage_history.h
    include/sak/file_explorer_status_center.h
    include/sak/file_explorer_transfer_worker.h
    include/sak/file_explorer_archive_worker.h
    include/sak/file_explorer_item_model.h
    include/sak/file_explorer_sort_filter_model.h
    include/sak/file_explorer_command_registry.h
    include/sak/file_explorer_session_store.h
    include/sak/file_explorer_tag_store.h
    include/sak/file_management_file_system.h
    include/sak/partition_manager_types.h
    include/sak/partition_file_system_registry.h
    include/sak/partition_file_system_tool_manifest.h
    include/sak/partition_file_system_tool_runner.h
    include/sak/storage_inventory_worker.h
    include/sak/partition_safety_validator.h
    include/sak/partition_script_builder.h
    include/sak/partition_operation_planner.h
    include/sak/partition_operation_queue.h
    include/sak/partition_executor.h
    include/sak/partition_manager_controller.h
    include/sak/partition_report_generator.h
    src/core/advanced_search_worker.cpp
    src/core/drive_root_type.cpp
    src/core/image_magic.cpp
    src/core/advanced_search_controller.cpp
    src/core/regex_pattern_library.cpp
    include/sak/advanced_search_types.h
    include/sak/advanced_search_worker.h
    include/sak/drive_root_type.h
    include/sak/image_magic.h
    include/sak/advanced_search_controller.h
    include/sak/regex_pattern_library.h
    # Advanced Uninstall core
    src/core/program_enumerator.cpp
    src/core/uninstall_worker.cpp
    src/core/leftover_scanner.cpp
    src/core/leftover_shared_item_guard.cpp
    src/core/system_records.cpp
    src/core/install_record_parsers.cpp
    src/core/install_footprint.cpp
    src/core/uninstall_change_journal.cpp
    src/core/windows_integration_scan.cpp
    src/core/user_accounts.cpp
    src/core/hive_lease.cpp
    src/core/offline_windows.cpp
    src/core/chocolatey_layout.cpp
    src/core/chocolatey_uninstall_worker.cpp
    src/core/cleanup_worker.cpp
    src/core/recycle_bin.cpp
    include/sak/recycle_bin.h
    src/core/restore_point_manager.cpp
    src/core/registry_snapshot_engine.cpp
    src/core/advanced_uninstall_controller.cpp
    include/sak/advanced_uninstall_types.h
    include/sak/program_enumerator.h
    include/sak/uninstall_worker.h
    include/sak/leftover_scanner.h
    include/sak/leftover_shared_item_guard.h
    include/sak/system_records.h
    include/sak/install_record_parsers.h
    include/sak/install_footprint.h
    include/sak/uninstall_change_journal.h
    include/sak/windows_integration_scan.h
    include/sak/user_accounts.h
    include/sak/hive_lease.h
    include/sak/offline_windows.h
    include/sak/chocolatey_layout.h
    include/sak/chocolatey_uninstall_worker.h
    include/sak/cleanup_worker.h
    include/sak/restore_point_manager.h
    include/sak/registry_snapshot_engine.h
    include/sak/advanced_uninstall_controller.h
    # Network Diagnostic core
    src/core/network_adapter_inspector.cpp
    src/core/connectivity_tester.cpp
    src/core/dns_diagnostic_tool.cpp
    src/core/port_scanner.cpp
    src/core/bandwidth_tester.cpp
    src/core/wifi_analyzer.cpp
    src/core/wifi_profile_scanner.cpp
    src/core/wifi_setup_script.cpp
    src/core/active_connections_monitor.cpp
    src/core/firewall_rule_auditor.cpp
    src/core/network_share_browser.cpp
    src/core/network_diagnostic_report_generator.cpp
    src/core/network_diagnostic_controller.cpp
    src/core/ethernet_config_manager.cpp
    src/core/network_adapter_admin.cpp
    src/core/network_reset_safeguard.cpp
    src/core/network_reset_recovery.cpp
    include/sak/network_adapter_admin.h
    include/sak/network_reset_safeguard.h
    include/sak/network_diagnostic_types.h
    include/sak/network_adapter_inspector.h
    include/sak/connectivity_tester.h
    include/sak/dns_diagnostic_tool.h
    include/sak/port_scanner.h
    include/sak/bandwidth_tester.h
    include/sak/wifi_analyzer.h
    include/sak/wifi_profile_scanner.h
    include/sak/active_connections_monitor.h
    include/sak/firewall_rule_auditor.h
    include/sak/network_share_browser.h
    include/sak/network_diagnostic_report_generator.h
    include/sak/network_diagnostic_controller.h
    include/sak/ethernet_config_manager.h
    include/sak/action_constants.h
    include/sak/layout_constants.h
    include/sak/message_box_helpers.h
    include/sak/network_constants.h
    include/sak/report_style_constants.h
    include/sak/style_constants.h
    # Email & PST/OST Inspector core
    src/core/pst_parser.cpp
    src/core/pst_named_properties.cpp
    src/core/pst_recurrence.cpp
    src/core/email_ics_writer.cpp
    include/sak/email_content_id.h
    include/sak/email_mime_layout.h
    src/core/pst_rtf_body.cpp
    src/core/mbox_parser.cpp
    src/core/email_search_worker.cpp
    src/core/email_export_worker.cpp
    src/core/email_folder_selection.cpp
    src/core/email_attachment_saver.cpp
    src/core/email_profile_manager.cpp
    src/core/email_report_generator.cpp
    src/core/email_inspector_controller.cpp
    include/sak/email_constants.h
    include/sak/email_types.h
    include/sak/pst_parser.h
    include/sak/pst_named_properties.h
    include/sak/pst_recurrence.h
    include/sak/email_ics_writer.h
    include/sak/pst_rtf_body.h
    include/sak/mbox_parser.h
    include/sak/reused_line_buffer.h
    include/sak/email_search_worker.h
    include/sak/email_export_worker.h
    include/sak/email_folder_selection.h
    include/sak/email_attachment_saver.h
    include/sak/email_view_ids.h
    include/sak/email_profile_manager.h
    include/sak/email_report_generator.h
    include/sak/email_inspector_controller.h
    # OST/PST Converter
    src/core/ost_converter_controller.cpp
    src/core/ost_conversion_worker.cpp
    src/core/eml_writer.cpp
    src/core/mbox_writer.cpp
    src/core/html_email_writer.cpp
    src/core/pdf_email_writer.cpp
    src/core/deleted_item_scanner.cpp
    src/core/conversion_report_generator.cpp
    include/sak/ost_converter_types.h
    include/sak/ost_converter_constants.h
    include/sak/ost_converter_controller.h
    include/sak/ost_conversion_worker.h
    include/sak/eml_writer.h
    include/sak/mbox_writer.h
    include/sak/html_email_writer.h
    include/sak/pdf_email_writer.h
    include/sak/deleted_item_scanner.h
    include/sak/conversion_report_generator.h
    # Offline Deployment (Chocolatey internalization)
    src/core/nuget_version_range.cpp
    src/core/nuget_dependency_resolver.cpp
    src/core/install_script_parser.cpp
    src/core/script_rewriter.cpp
    src/core/package_internalization_engine.cpp
    src/core/offline_deployment_worker.cpp
    src/core/package_list_manager.cpp
    include/sak/offline_deployment_constants.h
    include/sak/nuget_version_range.h
    include/sak/nuget_dependency_resolver.h
    include/sak/install_script_parser.h
    include/sak/script_rewriter.h
    include/sak/package_internalization_engine.h
    include/sak/offline_deployment_worker.h
    include/sak/package_list_manager.h
    # Quick-action framework and the network transfer runner
    include/sak/quick_action.h
    include/sak/quick_action_controller.h
    include/sak/running_operations.h
    src/core/network_transfer_runner.cpp
    include/sak/network_transfer_runner.h
    # The one public-address rule for a fetch of an address someone else chose (web_fetch,
    # download_file).
    src/core/public_address.cpp
    include/sak/public_address.h
)

# Threading infrastructure (part of sak_core)
set(SAK_THREADING_SOURCES
    src/threading/organizer_worker.cpp
    src/threading/duplicate_finder_worker.cpp
    src/threading/flash_worker.cpp
    src/threading/partition_apply_worker.cpp
    src/threading/network_probe_worker.cpp
    include/sak/organizer_worker.h
    include/sak/duplicate_finder_worker.h
    include/sak/flash_worker.h
    include/sak/partition_apply_worker.h
    include/sak/network_probe_worker.h
)

# GUI: the main window, panels, dialogs, wizards, widgets and theme (Qt Widgets).
set(SAK_GUI_SOURCES
    src/gui/main_window.cpp
    src/gui/running_work_exit_guard.cpp
    src/gui/accessibility_audit.cpp
    include/sak/accessibility_audit.h
    src/gui/view_empty_state.cpp
    include/sak/view_empty_state.h
    src/gui/checkable_header_view.cpp
    include/sak/checkable_header_view.h
    src/gui/file_explorer_properties_dialog.cpp
    include/sak/file_explorer_properties_dialog.h
    src/gui/ai_transcript_view.cpp
    include/sak/ai_transcript_view.h
    # The chat view (docs/AI_HARNESS_PORT_PLAN.md, UI1): the chat UI bundle in a web host view.
    src/gui/ai_chat/ai_webview_protocol.cpp
    src/gui/ai_chat/ai_chat_attachment_messages.cpp
    include/sak/ai_chat/ai_webview_protocol.h
    src/gui/ai_chat/ai_chat_bridge.cpp
    include/sak/ai_chat/ai_chat_bridge.h
    src/gui/ai_chat/ai_chat_theme.cpp
    include/sak/ai_chat/ai_chat_theme.h
    include/sak/ai_chat/ai_agent_session.h
    src/gui/ai_chat/ai_chat_controller.cpp
    include/sak/ai_chat/ai_chat_controller.h
    src/gui/ai_chat/ai_chat_web_view.cpp
    include/sak/ai_chat/ai_chat_web_view.h
    src/gui/ai_chat/ai_native_confirm_dialog.cpp
    include/sak/ai_chat/ai_native_confirm_dialog.h
    src/gui/ai_chat/ai_vault_unlock_dialog.cpp
    include/sak/ai_chat/ai_vault_unlock_dialog.h
    src/gui/ai_chat/ai_chat_gpu_setting.cpp
    include/sak/ai_chat/ai_chat_gpu_setting.h
    src/gui/ai_chat/ai_chat_settings_dialog.cpp
    include/sak/ai_chat/ai_chat_settings_dialog.h
    src/gui/ai_chat/ai_chat_report_bar.cpp
    include/sak/ai_chat/ai_chat_report_bar.h
    src/gui/ai_chat/ai_chat_resume_action.cpp
    include/sak/ai_chat/ai_chat_resume_action.h
    src/gui/ai_chat/ai_flow_chat_runs_forwarder.cpp
    include/sak/ai_chat/ai_flow_chat_runs_forwarder.h
    src/gui/ai_chat/ai_chat_workflow_chip.cpp
    include/sak/ai_chat/ai_chat_workflow_chip.h
    # What the chat runs on with the web host: the one tool runner, approvals, the open chat.
    src/gui/ai_chat/ai_chat_session_host.cpp
    include/sak/ai_chat/ai_chat_session_host.h
    src/gui/ai_chat/ai_chat_forwarding_session.cpp
    include/sak/ai_chat/ai_chat_forwarding_session.h
    src/gui/ai_chat/ai_chat_picker_catalog.cpp
    include/sak/ai_chat/ai_chat_picker_catalog.h
    src/gui/user_migration_panel.cpp
    src/gui/organizer_panel.cpp
    src/gui/file_explorer_sidebar.cpp
    src/gui/file_explorer_breadcrumb.cpp
    src/gui/file_explorer_icon_registry.cpp
    src/gui/file_explorer_command_bar.cpp
    src/gui/file_explorer_omnibar.cpp
    src/gui/file_explorer_status_center_widget.cpp
    src/gui/file_explorer_details_view.cpp
    src/gui/file_explorer_name_delegate.cpp
    src/gui/file_explorer_pane.cpp
    src/gui/file_explorer_details_pane.cpp
    src/gui/file_explorer_style.cpp
    src/gui/file_management_explorer_panel.cpp
    include/sak/main_window.h
    include/sak/running_work_exit_guard.h
    include/sak/user_migration_panel.h
    include/sak/organizer_panel.h
    include/sak/file_explorer_sidebar.h
    include/sak/file_explorer_breadcrumb.h
    include/sak/file_explorer_icon_registry.h
    include/sak/file_explorer_command_bar.h
    include/sak/file_explorer_omnibar.h
    include/sak/file_explorer_status_center_widget.h
    include/sak/file_explorer_details_view.h
    include/sak/file_explorer_name_delegate.h
    include/sak/file_explorer_pane.h
    include/sak/file_explorer_details_pane.h
    include/sak/file_explorer_style.h
    include/sak/file_management_explorer_panel.h
    src/gui/app_installation_panel.cpp
    src/gui/app_installation_panel_actions.cpp
    src/gui/app_installation_panel_table.cpp
    include/sak/app_installation_panel.h
    src/gui/vulnerability_panel.cpp
    include/sak/vulnerability_panel.h
    src/gui/per_user_customization_dialog.cpp
    include/sak/per_user_customization_dialog.h
    src/gui/busy_feedback.cpp
    include/sak/busy_feedback.h
    src/gui/user_profile_backup_wizard.cpp
    src/gui/user_profile_backup_wizard_pages.cpp
    src/gui/user_profile_backup_wizard_execute.cpp
    include/sak/user_profile_backup_wizard.h
    src/gui/user_profile_restore_wizard.cpp
    src/gui/user_profile_restore_wizard_pages.cpp
    src/gui/user_profile_restore_wizard_execute.cpp
    include/sak/user_profile_restore_wizard.h
    src/gui/image_flasher_panel.cpp
    include/sak/image_flasher_panel.h
    src/gui/partition_manager_panel.cpp
    include/sak/partition_manager_panel.h
    src/gui/windows_iso_download_dialog.cpp
    include/sak/windows_iso_download_dialog.h
    src/gui/linux_iso_download_dialog.cpp
    include/sak/linux_iso_download_dialog.h
    src/gui/image_flasher_settings_dialog.cpp
    include/sak/image_flasher_settings_dialog.h
    src/gui/install_summary_dialog.cpp
    include/sak/install_summary_dialog.h
    src/gui/detachable_log_window.cpp
    include/sak/detachable_log_window.h
    src/gui/panel_chrome.cpp
    include/sak/panel_chrome.h
    src/gui/location_picker.cpp
    include/sak/location_picker.h
    src/gui/multi_select_menu.cpp
    include/sak/multi_select_menu.h
    src/gui/ribbon_tool_button.cpp
    include/sak/ribbon_tool_button.h
    src/gui/follow_scroll_controller.cpp
    include/sak/follow_scroll_controller.h
    src/gui/windows11_theme.cpp
    include/sak/windows11_theme.h
    src/gui/wheel_policy.cpp
    include/sak/wheel_policy.h
    src/gui/window_fitted_combo_box.cpp
    include/sak/window_fitted_combo_box.h
    src/gui/button_label_layout.cpp
    include/sak/button_label_layout.h
    src/gui/combo_add_entry.cpp
    include/sak/combo_add_entry.h
    src/gui/dialog_button_tones.cpp
    src/gui/field_height_policy.cpp
    include/sak/field_height_policy.h
    src/gui/field_label_policy.cpp
    include/sak/field_label_policy.h
    src/gui/item_view_rows.cpp
    include/sak/item_view_rows.h
    src/gui/screen_fit.cpp
    include/sak/screen_fit.h
    src/gui/section_separator.cpp
    include/sak/section_separator.h
    include/sak/dialog_button_tones.h
    src/gui/single_instance_guard.cpp
    include/sak/single_instance_guard.h
    src/gui/splash_screen.cpp
    include/sak/splash_screen.h
    src/gui/diagnostic_benchmark_panel.cpp
    src/gui/diagnostic_benchmark_panel_slots.cpp
    include/sak/diagnostic_benchmark_panel.h
    src/gui/info_button.cpp
    include/sak/info_button.h
    # WiFi Manager panel + bundled QR library
    src/gui/whole_tabs_tab_bar.cpp
    src/gui/wifi_manager_panel.cpp
    include/sak/wifi_manager_panel.h
    src/third_party/qrcodegen/qrcodegen.cpp
    src/third_party/qrcodegen/qrcodegen.hpp
    src/gui/advanced_search_panel.cpp
    include/sak/advanced_search_panel.h
    # Advanced Uninstall panel
    src/gui/advanced_uninstall_panel.cpp
    src/gui/advanced_uninstall_panel_dialogs.cpp
    include/sak/advanced_uninstall_panel.h
    # Network Diagnostic panel
    src/gui/network_diagnostic_panel.cpp
    include/sak/network_diagnostic_panel.h
    # Email & PST/OST Inspector panel
    src/gui/email_inspector_panel.cpp
    include/sak/email_inspector_panel.h
    src/gui/email_preview_pane.cpp
    include/sak/email_preview_pane.h
    src/gui/email_preview_view_adapter.cpp
    include/sak/email_preview_view_adapter.h
    src/gui/email_remote_image_fetch.cpp
    include/sak/email_remote_image_fetch.h
    src/gui/email_preview_content.cpp
    include/sak/email_preview_content.h
    src/gui/email_file_scanner_dialog.cpp
    include/sak/email_file_scanner_dialog.h
    src/gui/email_contacts_dialog.cpp
    include/sak/email_contacts_dialog.h
    src/gui/email_calendar_dialog.cpp
    include/sak/email_calendar_dialog.h
    src/gui/email_attachments_browser_dialog.cpp
    include/sak/email_attachments_browser_dialog.h
    # OST/PST Converter panel
    src/gui/ost_converter_widget.cpp
    include/sak/ost_converter_widget.h
    # A panel's one sub-tab row (the AI panel's Chat and Workflows)
    src/gui/panel_sub_tabs.cpp
    include/sak/panel_sub_tabs.h
    # Workflows, a sub-tab of the AI panel
    src/gui/flows_panel.cpp
    src/gui/flows_panel_run.cpp
    include/sak/flows_panel.h
    src/gui/flow_outline_view.cpp
    include/sak/flow_outline_view.h
    src/gui/flow_import_dialog.cpp
    include/sak/flow_import_dialog.h
    src/gui/flows_bridge.cpp
    include/sak/flows_bridge.h
    src/gui/flow_web_canvas.cpp
    include/sak/flow_web_canvas.h
)

# AI assistant core: orchestration, providers, tool policy and dispatch, MCP sessions, stores.
# Always built: the AI unit tests are not conditional on SAK_ENABLE_AI_ASSISTANT. Without the
# assistant panel nothing in the application references it, so none of it is linked in.
set(SAK_AI_CORE_SOURCES
    src/ai/ai_credential_store.cpp
    src/ai/ai_cancellation_token.cpp
    src/ai/ai_command_guard.cpp
    src/ai/ai_command_tool_planner.cpp
    src/ai/ai_chat_title.cpp
    src/ai/ai_conversation_record_log.cpp
    src/ai/ai_conversation_store.cpp
    src/ai/ai_conversation_context_records.cpp
    src/ai/ai_execution_broker.cpp
    src/ai/ai_human_gate.cpp
    src/ai/ai_human_gate_store.cpp
    src/ai/ai_lease_manager.cpp
    src/ai/ai_local_tool_definitions.cpp
    src/ai/ai_mcp_http_client.cpp
    src/ai/ai_mcp_idle_reaper.cpp
    src/ai/ai_mcp_session_pool.cpp
    src/ai/ai_mcp_stdio_session.cpp
    src/ai/ai_model_call_id.cpp
    src/ai/ai_model_capability.cpp
    src/ai/ai_model_client.cpp
    src/ai/ai_model_credential_source.cpp
    src/ai/ai_model_credential_store.cpp
    src/ai/ai_model_endpoint.cpp
    src/ai/ai_model_list.cpp
    src/ai/ai_chat_spend.cpp
    src/ai/ai_model_cost.cpp
    src/ai/ai_model_picker.cpp
    src/ai/ai_model_price.cpp
    src/ai/ai_model_selection.cpp
    src/ai/ai_model_user_facts.cpp
    src/ai/ai_models_dev_catalogue.cpp
    src/ai/ai_model_transport.cpp
    src/ai/ai_model_vendor.cpp
    src/ai/ai_model_wire_anthropic.cpp
    src/ai/ai_model_wire_chat.cpp
    src/ai/ai_model_wire_gemini.cpp
    src/ai/ai_model_wire_ollama.cpp
    src/ai/ai_model_wire_responses.cpp
    src/ai/ai_model_wire_shared.cpp
    src/ai/ai_multi_vendor_model_client.cpp
    src/ai/ai_browser_launch.cpp
    src/ai/ai_oauth_loopback.cpp
    src/ai/ai_openrouter_sign_in.cpp
    src/ai/ai_id_token.cpp
    src/ai/ai_chatgpt_sign_in.cpp
    src/ai/ai_device_code_sign_in.cpp
    src/ai/ai_azure_entra_sign_in.cpp
    src/ai/ai_aws_sigv4.cpp
    src/ai/ai_aws_event_stream.cpp
    src/ai/ai_model_wire_bedrock.cpp
    src/ai/ai_aws_sso_sign_in.cpp
    src/ai/ai_orchestrator.cpp
    src/ai/ai_offline_downloader_tool_runner.cpp
    src/ai/ai_package_tool_planner.cpp
    src/ai/ai_package_selection.cpp
    src/ai/ai_paths.cpp
    src/ai/ai_prompt_assembler.cpp
    src/ai/ai_provider_gateway.cpp
    src/ai/ai_provider_gateway_authorization.cpp
    src/ai/ai_provider_gateway_tool_runner.cpp
    src/ai/ai_provider_registry.cpp
    src/ai/ai_recovery_policy.cpp
    src/ai/ai_async_tool_runner.cpp
    src/ai/ai_skill.cpp
    src/ai/ai_skill_store.cpp
    src/ai/ai_sse_decoder.cpp
    src/ai/ai_store_file_loader.cpp
    src/ai/ai_report_render.cpp
    src/ai/ai_run_state.cpp
    src/ai/ai_run_state_store.cpp
    src/ai/ai_subagent_runner.cpp
    src/ai/ai_subagent_tool_executor.cpp
    src/ai/ai_token_usage_tracker.cpp
    src/ai/ai_tool_call_router.cpp
    src/ai/ai_tool_dispatcher.cpp
    src/ai/ai_tool_health_ledger.cpp
    src/ai/ai_tool_loop_detector.cpp
    src/ai/ai_tool_policy.cpp
    src/ai/ai_tool_result_recorder.cpp
    src/ai/ai_tool_turn.cpp
    src/ai/ai_trace_store.cpp
    src/ai/ai_turn_history.cpp
    src/ai/ai_unattended_session.cpp
    src/ai/ai_workflow_powershell_tool_runner.cpp
    src/ai/ai_workflow_store.cpp
    src/ai/ai_workflow_template.cpp
    src/ai/agent/ai_agent_event.cpp
    src/ai/agent/ai_agent_event_json.cpp
    src/ai/agent/ai_compaction.cpp
    src/ai/agent/ai_compaction_history.cpp
    src/ai/agent/ai_compaction_policy.cpp
    src/ai/agent/ai_context_meter.cpp
    src/ai/agent/ai_conversation.cpp
    src/ai/agent/ai_observation_pack.cpp
    src/ai/agent/ai_transcript_item.cpp
    src/ai/agent/ai_agent_session_engine.cpp
    src/ai/agent/ai_approval_gate_recorder.cpp
    src/ai/agent/ai_chat_context.cpp
    src/ai/agent/ai_chat_history_facts.cpp
    src/ai/agent/ai_chat_report.cpp
    src/ai/agent/ai_chat_session_factory.cpp
    src/ai/agent/ai_model_requester.cpp
    src/ai/agent/ai_repeat_guard.cpp
    src/ai/agent/ai_session_fork.cpp
    src/ai/agent/ai_session_item_log.cpp
    src/ai/agent/ai_session_naming.cpp
    src/ai/agent/ai_session_restore.cpp
    src/ai/agent/ai_session_resume.cpp
    src/ai/agent/ai_steering_queue.cpp
    src/ai/agent/ai_system_prompt.cpp
    src/ai/agent/ai_tool_scheduler.cpp
    src/ai/agent/ai_turn_error.cpp
    src/ai/agent/ai_turn_loop.cpp
    src/ai/agent/ai_turn_request_composer.cpp
    src/ai/agent/ai_vault_gate.cpp
    src/ai/agent/ai_question_rules.cpp
    src/ai/agent/ai_question_registry.cpp
    src/ai/agent/ai_question_cards.cpp
    src/ai/agent/ai_attached_workflow.cpp
    src/ai/agent/ai_todo_state.cpp
    src/ai/agent/ai_session_tool_definitions.cpp
    src/ai/agent/ai_session_tool_runner.cpp
    src/ai/agent/ai_session_run_items.cpp
    src/ai/agent/ai_chat_run_routes.cpp
    src/ai/approval/ai_approval_service.cpp
    src/ai/approval/ai_permission_engine.cpp
    src/ai/approval/ai_restore_point_service.cpp
    src/ai/tools/ai_app_action_tool_handler.cpp
    src/ai/tools/ai_command_tool_handler.cpp
    src/ai/tools/ai_download_tool_handler.cpp
    src/ai/tools/ai_elevation_holds.cpp
    src/ai/tools/ai_family_tool_runner.cpp
    src/ai/tools/ai_gateway_tool_handler.cpp
    src/ai/tools/ai_offline_tool_handler.cpp
    src/ai/tools/ai_package_tool_handler.cpp
    src/ai/tools/ai_product_tool_runner.cpp
    src/ai/tools/ai_screenshot_tool_handler.cpp
    src/ai/tools/ai_session_search_tool_handler.cpp
    src/ai/tools/ai_skill_tool_handler.cpp
    src/ai/tools/ai_subagent_child_calls.cpp
    src/ai/tools/ai_subagent_tool_handler.cpp
    src/ai/tools/ai_flow_tool_handler.cpp
    src/ai/ai_artifact_store.cpp
    src/ai/tools/ai_tool_artifacts.cpp
    src/ai/tools/ai_web_fetch.cpp
    src/ai/tools/ai_web_fetch_body.cpp
    src/ai/tools/ai_web_fetch_tool_handler.cpp
    src/ai/tools/ai_web_fetch_transport.cpp
    include/sak/ai/ai_async_tool_runner.h
    include/sak/ai/ai_credential_store.h
    include/sak/ai/ai_cancellation_token.h
    include/sak/ai/ai_command_guard.h
    include/sak/ai/ai_command_tool_planner.h
    include/sak/ai/ai_chat_title.h
    include/sak/ai/ai_conversation_record_log.h
    include/sak/ai/ai_conversation_files.h
    include/sak/ai/ai_conversation_store.h
    include/sak/ai/ai_execution_broker.h
    include/sak/ai/ai_human_gate.h
    include/sak/ai/ai_human_gate_store.h
    include/sak/ai/ai_lease_manager.h
    include/sak/ai/ai_local_tool_definitions.h
    include/sak/ai/ai_mcp_http_client.h
    include/sak/ai/ai_mcp_idle_reaper.h
    include/sak/ai/ai_mcp_jsonrpc.h
    include/sak/ai/ai_mcp_session_pool.h
    include/sak/ai/ai_mcp_stdio_session.h
    include/sak/ai/ai_model_call_id.h
    include/sak/ai/ai_model_capability.h
    include/sak/ai/ai_model_client.h
    include/sak/ai/ai_model_credential_source.h
    include/sak/ai/ai_model_endpoint.h
    include/sak/ai/ai_model_list.h
    include/sak/ai/ai_chat_spend.h
    include/sak/ai/ai_model_cost.h
    include/sak/ai/ai_model_credential_store.h
    include/sak/ai/ai_model_picker.h
    include/sak/ai/ai_model_price.h
    include/sak/ai/ai_model_selection.h
    include/sak/ai/ai_model_user_facts.h
    include/sak/ai/ai_models_dev_catalogue.h
    include/sak/ai/ai_model_transport.h
    include/sak/ai/ai_model_vendor.h
    include/sak/ai/ai_model_wire.h
    include/sak/ai/ai_model_wire_anthropic.h
    include/sak/ai/ai_model_wire_chat.h
    include/sak/ai/ai_model_wire_gemini.h
    include/sak/ai/ai_model_wire_ollama.h
    include/sak/ai/ai_model_wire_responses.h
    include/sak/ai/ai_model_wire_shared.h
    include/sak/ai/ai_multi_vendor_model_client.h
    include/sak/ai/ai_browser_launch.h
    include/sak/ai/ai_oauth_loopback.h
    include/sak/ai/ai_openrouter_sign_in.h
    include/sak/ai/ai_id_token.h
    include/sak/ai/ai_chatgpt_sign_in.h
    include/sak/ai/ai_device_code_sign_in.h
    include/sak/ai/ai_azure_entra_sign_in.h
    include/sak/ai/ai_aws_sigv4.h
    include/sak/ai/ai_aws_event_stream.h
    include/sak/ai/ai_model_wire_bedrock.h
    include/sak/ai/ai_aws_sso_sign_in.h
    include/sak/ai/ai_orchestrator.h
    include/sak/ai/ai_offline_downloader_tool_runner.h
    include/sak/ai/ai_package_tool_planner.h
    include/sak/ai/ai_package_selection.h
    include/sak/ai/ai_paths.h
    include/sak/ai/ai_prompt_assembler.h
    include/sak/ai/ai_provider_gateway.h
    include/sak/ai/ai_provider_gateway_tool_runner.h
    include/sak/ai/ai_provider_registry.h
    include/sak/ai/ai_recovery_policy.h
    include/sak/ai/ai_skill.h
    include/sak/ai/ai_skill_store.h
    include/sak/ai/ai_sse_decoder.h
    include/sak/ai/ai_store_file_loader.h
    include/sak/ai/ai_report_render.h
    include/sak/ai/ai_run_state.h
    include/sak/ai/ai_run_state_store.h
    include/sak/ai/ai_subagent_runner.h
    include/sak/ai/ai_subagent_tool_executor.h
    include/sak/ai/ai_tool_loop_detector.h
    include/sak/ai/ai_token_usage_tracker.h
    include/sak/ai/ai_tool_call_context.h
    include/sak/ai/ai_tool_call_router.h
    include/sak/ai/ai_tool_dispatcher.h
    include/sak/ai/ai_tool_error.h
    include/sak/ai/ai_tool_health_ledger.h
    include/sak/ai/ai_tool_policy.h
    include/sak/ai/ai_tool_result_recorder.h
    include/sak/ai/ai_tool_turn.h
    include/sak/ai/ai_trace_store.h
    include/sak/ai/ai_turn_history.h
    include/sak/ai/ai_unattended_session.h
    include/sak/ai/ai_workflow_placeholders.h
    include/sak/ai/ai_workflow_powershell_tool_runner.h
    include/sak/ai/ai_workflow_store.h
    include/sak/ai/ai_workflow_template.h
    include/sak/ai/openai_response_types.h
    include/sak/ai/ai_harness_constants.h
    include/sak/ai/agent/ai_agent_event.h
    include/sak/ai/agent/ai_agent_event_json.h
    include/sak/ai/agent/ai_compaction.h
    include/sak/ai/agent/ai_compaction_history.h
    include/sak/ai/agent/ai_compaction_policy.h
    include/sak/ai/agent/ai_context_meter.h
    include/sak/ai/agent/ai_context_stage.h
    include/sak/ai/agent/ai_conversation.h
    include/sak/ai/agent/ai_observation_pack.h
    include/sak/ai/agent/ai_transcript_item.h
    include/sak/ai/agent/ai_agent_session_engine.h
    include/sak/ai/agent/ai_approval_gate_recorder.h
    include/sak/ai/agent/ai_chat_context.h
    include/sak/ai/agent/ai_chat_history_facts.h
    include/sak/ai/agent/ai_chat_report.h
    include/sak/ai/agent/ai_chat_session_factory.h
    include/sak/ai/agent/ai_model_requester.h
    include/sak/ai/agent/ai_repeat_guard.h
    include/sak/ai/agent/ai_session_fork.h
    include/sak/ai/agent/ai_session_item_log.h
    include/sak/ai/agent/ai_session_naming.h
    include/sak/ai/agent/ai_session_restore.h
    include/sak/ai/agent/ai_session_resume.h
    include/sak/ai/agent/ai_steering_queue.h
    include/sak/ai/agent/ai_system_prompt.h
    include/sak/ai/agent/ai_tool_scheduler.h
    include/sak/ai/agent/ai_turn_error.h
    include/sak/ai/agent/ai_turn_loop.h
    include/sak/ai/agent/ai_turn_seams.h
    include/sak/ai/agent/ai_turn_request_composer.h
    include/sak/ai/agent/ai_vault_gate.h
    include/sak/ai/agent/ai_chat_run_events.h
    include/sak/ai/agent/ai_question_rules.h
    include/sak/ai/agent/ai_question_registry.h
    include/sak/ai/agent/ai_question_cards.h
    include/sak/ai/agent/ai_attached_workflow.h
    include/sak/ai/agent/ai_open_questions.h
    include/sak/ai/agent/ai_todo_state.h
    include/sak/ai/agent/ai_session_tool_definitions.h
    include/sak/ai/agent/ai_session_tool_runner.h
    include/sak/ai/agent/ai_session_run_items.h
    include/sak/ai/agent/ai_chat_run_routes.h
    include/sak/ai/approval/ai_approval_service.h
    include/sak/ai/approval/ai_native_confirm_presenter.h
    include/sak/ai/approval/ai_permission_engine.h
    include/sak/ai/approval/ai_restore_point_service.h
    include/sak/ai/tools/ai_app_action_tool_handler.h
    include/sak/ai/tools/ai_command_tool_handler.h
    include/sak/ai/tools/ai_download_tool_handler.h
    include/sak/ai/tools/ai_elevation_holds.h
    include/sak/ai/tools/ai_family_tool_runner.h
    include/sak/ai/tools/ai_gateway_tool_handler.h
    include/sak/ai/tools/ai_offline_tool_handler.h
    include/sak/ai/tools/ai_package_tool_handler.h
    include/sak/ai/tools/ai_product_tool_runner.h
    include/sak/ai/tools/ai_screenshot_tool_handler.h
    include/sak/ai/tools/ai_session_search_tool_handler.h
    include/sak/ai/tools/ai_skill_tool_handler.h
    include/sak/ai/tools/ai_subagent_child_calls.h
    include/sak/ai/tools/ai_subagent_tool_handler.h
    include/sak/ai/tools/ai_flow_tool_handler.h
    include/sak/ai/ai_artifact_store.h
    include/sak/ai/tools/ai_tool_artifacts.h
    include/sak/ai/tools/ai_tool_family_handler.h
    include/sak/ai/tools/ai_tool_json.h
    include/sak/ai/tools/ai_tool_runner.h
    include/sak/ai/tools/ai_web_fetch.h
    include/sak/ai/tools/ai_web_fetch_body.h
    include/sak/ai/tools/ai_web_fetch_tool_handler.h
    include/sak/ai/tools/ai_web_fetch_transport.h
)

# Workflows ("Flows" in code): the strict store, schema, linter and catalog of the technician's
# workflows. Its own library so a change here rebuilds only it and its tests.
set(SAK_FLOW_SOURCES
    src/flow/flow_builtin_manifest.cpp
    src/flow/flow_bundle.cpp
    src/flow/flow_catalog.cpp
    src/flow/flow_change_log.cpp
    src/flow/flow_chat_runs_service.cpp
    src/flow/flow_document.cpp
    src/flow/flow_file_io.cpp
    src/flow/flow_goto.cpp
    src/flow/flow_harness_cards.cpp
    src/flow/flow_harness_disks.cpp
    src/flow/flow_harness_host.cpp
    src/flow/flow_history.cpp
    src/flow/flow_ids.cpp
    src/flow/flow_json.cpp
    src/flow/flow_legacy_converter.cpp
    src/flow/flow_legacy_migration.cpp
    src/flow/flow_legacy_reader.cpp
    src/flow/flow_library.cpp
    src/flow/flow_lint.cpp
    src/flow/flow_lint_internal.h
    src/flow/flow_lint_policy.cpp
    src/flow/flow_policy.cpp
    src/flow/flow_qc.cpp
    src/flow/flow_report.cpp
    src/flow/flow_run.cpp
    src/flow/flow_run_store.cpp
    src/flow/flow_runner.cpp
    src/flow/flow_runner_steps.cpp
    src/flow/flow_schema.cpp
    src/flow/flow_schema_check.cpp
    src/flow/flow_store.cpp
    src/flow/flow_substitution.cpp
    include/sak/flow/flow_builtin_manifest.h
    include/sak/flow/flow_bundle.h
    include/sak/flow/flow_catalog.h
    include/sak/flow/flow_change_log.h
    include/sak/flow/flow_chat_runs.h
    include/sak/flow/flow_chat_runs_service.h
    include/sak/flow/flow_document.h
    include/sak/flow/flow_file_io.h
    include/sak/flow/flow_goto.h
    include/sak/flow/flow_harness_host.h
    include/sak/flow/flow_history.h
    include/sak/flow/flow_ids.h
    include/sak/flow/flow_json.h
    include/sak/flow/flow_legacy_converter.h
    include/sak/flow/flow_legacy_migration.h
    include/sak/flow/flow_legacy_reader.h
    include/sak/flow/flow_library.h
    include/sak/flow/flow_lint.h
    include/sak/flow/flow_policy.h
    include/sak/flow/flow_qc.h
    include/sak/flow/flow_report.h
    include/sak/flow/flow_run.h
    include/sak/flow/flow_run_host.h
    include/sak/flow/flow_run_store.h
    include/sak/flow/flow_runner.h
    include/sak/flow/flow_schema.h
    include/sak/flow/flow_store.h
    include/sak/flow/flow_substitution.h
)

if(SAK_ENABLE_AI_ASSISTANT)
    list(APPEND SAK_GUI_SOURCES
        src/gui/ai_assistant_panel.cpp
        include/sak/ai_assistant_panel.h
        # The GUI-thread screen grab the screenshot tool family is handed.
        src/gui/ai_screen_grab.cpp
        include/sak/ai_screen_grab.h
        # The Accounts dialog the 0.10.0 chat opens (its provider list's "Accounts..." entry).
        src/gui/ai_accounts_dialog.cpp
        include/sak/ai_accounts_dialog.h
    )
endif()

# Quick actions (part of sak_core: the app-action service seeds them and the elevated helper runs
# the ones that need administrator rights, neither through a widget)
set(SAK_QUICK_ACTIONS_SOURCES
    # System Optimization
    src/actions/optimize_power_settings_action.cpp

    # Maintenance
    src/actions/verify_system_files_action.cpp
    src/actions/check_disk_errors_action.cpp
    src/actions/reset_network_action.cpp
    src/actions/microsoft_defender_action.cpp

    # Troubleshooting
    src/actions/generate_system_report_action.cpp

    # Emergency Recovery
    src/actions/screenshot_settings_action.cpp
    src/actions/backup_bitlocker_keys_action.cpp

    # Headers for all actions
    include/sak/actions/optimize_power_settings_action.h
    include/sak/actions/verify_system_files_action.h
    include/sak/actions/check_disk_errors_action.h
    include/sak/actions/reset_network_action.h
    include/sak/actions/microsoft_defender_action.h
    include/sak/actions/generate_system_report_action.h
    include/sak/actions/screenshot_settings_action.h
    include/sak/actions/backup_bitlocker_keys_action.h
)

# The ${key} placeholder grammar of a workflow step (sak::flow): the substitutor and the proofs
# that a shell command template is safe to fill. Qt Core only. The Workflows engine (sak_flow) owns
# it, but it is its own library because the old chat workflow path in sak_ai_core (orchestrator,
# template loader) still calls it through sak/ai/ai_workflow_placeholders.h until phase F deletes
# that path, and sak_flow links sak_ai_core: inside sak_flow it would make a link cycle.
set(SAK_FLOW_PLACEHOLDER_SOURCES
    src/flow/flow_placeholders.cpp
    include/sak/flow/flow_placeholders.h
)

# Secret redaction: the one catalog of what names a secret (keyNamesASecret) and the text and
# JSON redactors built on it. Qt Core only. It is its own library because two processes need the
# SAME rules: the AI layer before it persists or logs anything, and the win32 MCP server before a
# tool result reaches the model. The server links no other first-party library, and while this
# lived in sak_ai_core it kept a weaker list of its own (NEW-10).
set(SAK_SECRET_REDACTION_SOURCES
    src/ai/ai_secret_redaction.cpp
    include/sak/ai/ai_secret_redaction.h
)

# Untrusted html, cleaned (sanitizeHtml) or reduced to text (htmlAsText): the one tag scanner,
# for the web host's email preview and the email tools in sak_core (include/sak/html_scanner.h).
# QtCore only (configure checks it below): the policy DLL links it and links no sak_foundation.
set(SAK_HTML_SCANNER_SOURCES
    src/core/html_scanner.cpp
    include/sak/html_scanner.h
)

# The web host's decisions (docs/WEB_HOST_PLAN.md): which URL a page may load (its own qrc: prefix),
# whether an entry file may load, the CSP, the frames no page may reach, the bridge's message
# checks, flood limits and secret guard, how content is cleaned and shown (one data: document with
# its images inlined, or its text-only rendering), what each profile allows and the page's theme
# variables. QtCore, QtGui's image reader and the one secret
# catalog, no QtWebEngine, so every rule is unit-tested on any machine; sak_web_host below is the
# glue that asks it.
set(SAK_WEB_HOST_POLICY_SOURCES
    src/gui/web_host/web_host_bundle_policy.cpp
    src/gui/web_host/web_host_manifest_policy.cpp
    src/gui/web_host/web_host_csp_policy.cpp
    src/gui/web_host/web_host_request_policy.cpp
    src/gui/web_host/web_host_navigation_policy.cpp
    src/gui/web_host/web_host_bridge_policy.cpp
    src/gui/web_host/web_host_flood_policy.cpp
    src/gui/web_host/web_host_secret_guard_policy.cpp
    src/gui/web_host/web_host_frame_policy.cpp
    src/gui/web_host/web_host_bridge.cpp
    src/gui/web_host/web_host_cid_policy.cpp
    src/gui/web_host/web_host_sanitizer_policy.cpp
    src/gui/web_host/web_host_profile_policy.cpp
    src/gui/web_host/web_host_runtime_policy.cpp
    src/gui/web_host/web_host_runtime_prepare.cpp
    src/gui/web_host/web_host_workdir_policy.cpp
    src/gui/web_host/web_host_theme_policy.cpp
    include/sak/web_host_export.h
    include/sak/web_host_policy.h
    include/sak/web_host_manifest.h
    include/sak/web_host_bridge.h
    include/sak/web_host_runtime.h
    include/sak/web_host_style_constants.h
    include/sak/theme_palette_spec.h
)

# The web host's QtWebEngine glue (sak_web_host.dll, delay-loaded): WebHostView and the factory
# a consumer calls (createWebHostView), the profile, the request interceptor, the page, the
# QWebChannel set-up and the scoped working directory. Built only with SAK_WEB_HOST (below).
set(SAK_WEB_HOST_SOURCES
    src/gui/web_host/web_host_runtime.cpp
    src/gui/web_host/web_host_handlers.cpp
    src/gui/web_host/web_host_page.cpp
    src/gui/web_host/web_host_view.cpp
    src/gui/web_host/web_host_view_handle.cpp
    include/sak/web_host_internal.h
    include/sak/web_host_view.h
    include/sak/web_host_view_api.h
)

# What each module that delay-loads sak_web_host.dll compiles in (sak_link_web_host): whether the
# DLL and everything it imports can be loaded, asked once without crashing, and the program's
# folders and log the glue is handed (WebHostServices).
set(SAK_WEB_HOST_LOADER_SOURCES
    src/gui/web_host/web_host_loader.cpp
    include/sak/web_host_loader.h
)

# Win32 MCP server and Chrome browser-control host. They are folded into the application binary
# instead of a second exe: main() dispatches to the helper modes (env var / chrome-extension
# origin) before any GUI init. Raw Win32 and the Chrome DevTools Protocol. The browser-extension
# installer drives the assistant panel's Install/Uninstall button in-process.
set(SAK_WIN32MCP_SOURCES
    src/win32mcp/win32_mcp_entry.cpp
    src/win32mcp/win32_mcp_dispatch.cpp
    src/win32mcp/win32_mcp_tools.cpp
    src/win32mcp/win32_mcp_desktop.cpp
    src/win32mcp/win32_mcp_dialog_choice.cpp
    src/win32mcp/win32_mcp_uia_ref.cpp
    src/win32mcp/win32_mcp_capture.cpp
    src/win32mcp/win32_mcp_geometry.cpp
    src/win32mcp/win32_mcp_ocr.cpp
    src/win32mcp/win32_mcp_text_match.cpp
    src/win32mcp/win32_mcp_json_clamp.cpp
    src/win32mcp/win32_mcp_watch.cpp
    src/win32mcp/win32_mcp_fingerprint.cpp
    src/win32mcp/win32_mcp_input.cpp
    src/win32mcp/win32_mcp_input_plan.cpp
    src/win32mcp/win32_mcp_key_chord.cpp
    src/win32mcp/browser_contract.cpp
    src/win32mcp/browser_bridge.cpp
    src/win32mcp/browser_bridge_security.cpp
    src/win32mcp/browser_bridge_pipe.cpp
    src/win32mcp/browser_bridge_pipe_common.cpp
    src/win32mcp/browser_bridge_relay.cpp
    src/win32mcp/browser_bridge_relay_common.cpp
    src/win32mcp/browser_control.cpp
    src/win32mcp/browser_uploads.cpp
    src/win32mcp/native_messaging.cpp
    src/win32mcp/windows_process_identity.cpp
    src/win32mcp/browser_extension_installer.cpp
    src/win32mcp/browser_control_status.cpp
    include/sak/win32mcp/win32_mcp_entry.h
    include/sak/win32mcp/win32_mcp_desktop.h
    include/sak/win32mcp/win32_mcp_capture.h
    include/sak/win32mcp/win32_mcp_ocr.h
    include/sak/win32mcp/win32_mcp_watch.h
    include/sak/win32mcp/win32_mcp_input.h
    include/sak/win32mcp/browser_extension_installer.h
    include/sak/win32mcp/browser_control_status.h
)

# Main entry point
set(MAIN_SOURCE src/main.cpp)

# Windows resource file for icon and version info
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/sak_utility.manifest.in"
    "${CMAKE_CURRENT_BINARY_DIR}/sak_utility.manifest"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/sak_utility.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/sak_utility.rc"
    @ONLY
)
set(RESOURCE_FILES "${CMAKE_CURRENT_BINARY_DIR}/sak_utility.rc")

# sak_add_version_resource(<target> <description>): the app icon and the Windows version resource
# of a program S.A.K. ships, from resources/sak_version_info.rc.in: the icon, the description,
# product, company and the version from project(). Explorer and the UAC prompt draw the program by
# its icon and name it by the description; a program without them shows Windows' generic program
# icon and its bare file name (the v0.9.3-rc.2 dry run, the helper's UAC prompt).
# test_program_version_resources and test_program_resources fail on a shipped program without them.
function(sak_add_version_resource target description)
    set(SAK_VERSION_INFO_NAME "${target}")
    set(SAK_VERSION_INFO_DESCRIPTION "${description}")
    set(_sak_rc "${CMAKE_CURRENT_BINARY_DIR}/version_info/${target}_version.rc")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/resources/sak_version_info.rc.in" "${_sak_rc}" @ONLY)
    target_sources(${target} PRIVATE "${_sak_rc}")
endfunction()

# The program's Qt resources (processed by AUTORCC), as ONE list: the program takes it, and so does
# every test that builds the main window or the AI panel (sak_add_product_resources in
# tests/CMakeLists.txt), so such a suite sees the tabs as they ship. test_main_window_help linked
# only icons.qrc and its AI tab showed a "catalogue missing" error, not the chat (P3-B9).
set(SAK_PRODUCT_QRC_FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons.qrc")
if(SAK_ENABLE_AI_ASSISTANT)
    list(APPEND SAK_PRODUCT_QRC_FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/ai.qrc")
endif()

# ============================================================================
# Build-integrated static analysis -- configure BEFORE any target is created.
# ============================================================================
#
# CMAKE_CXX_CLANG_TIDY and CMAKE_CXX_CPPCHECK initialize target properties at target creation
# time. Defining them below add_executable/add_library leaves every existing target uninstrumented
# while configure still prints ENABLED. Keep this block before sak_lzfse and every product/test
# target so an opt-in analysis build runs what it claims.
option(ENABLE_CLANG_TIDY "Enable clang-tidy analysis during build" OFF)

if(ENABLE_CLANG_TIDY)
    find_program(CLANG_TIDY clang-tidy)
    if(CLANG_TIDY)
        set(CMAKE_CXX_CLANG_TIDY
            ${CLANG_TIDY}
            --warnings-as-errors=*
            --header-filter=include/sak/.*\.h$
        )
        message(STATUS "clang-tidy:         ENABLED (warnings-as-errors)")
    else()
        message(FATAL_ERROR
            "ENABLE_CLANG_TIDY is ON but clang-tidy was not found on PATH. Install it (LLVM, or "
            "the 'C++ Clang tools for Windows' Visual Studio component), or configure with "
            "-DENABLE_CLANG_TIDY=OFF.")
    endif()
endif()

option(ENABLE_CPPCHECK "Enable cppcheck analysis during build" OFF)

if(ENABLE_CPPCHECK)
    find_program(CPPCHECK cppcheck HINTS "C:/Program Files/Cppcheck")
    if(CPPCHECK)
        set(CMAKE_CXX_CPPCHECK
            ${CPPCHECK}
            --enable=all
            --check-level=exhaustive
            --inconclusive
            --std=c++23
            --error-exitcode=1
            --force
            --inline-suppr
            --platform=win64
            --quiet
            --suppressions-list=${CMAKE_CURRENT_SOURCE_DIR}/cppcheck_suppressions.txt
        )
        message(STATUS "cppcheck:           ENABLED (exhaustive, all checks, C++23)")
    else()
        message(FATAL_ERROR
            "ENABLE_CPPCHECK is ON but cppcheck was not found (searched PATH and "
            "'C:/Program Files/Cppcheck'). Install it from https://cppcheck.sourceforge.io/, "
            "or configure with -DENABLE_CPPCHECK=OFF.")
    endif()
endif()

# ============================================================================
# Vendored lzfse/lzvn reference library (Apple, BSD-3) for HFS+ decmpfs codecs
# ============================================================================

# S.A.K.-authored adapter code is compiled separately under the project's normal /W4 /WX policy.
# Its quoted includes are vendored headers, so only those include paths are SYSTEM. The resulting
# object is archived into sak_lzfse below without inheriting that target's upstream-only /w.
add_library(sak_lzfse_shim OBJECT
    src/core/sak_lzvn_shim.c
)
target_include_directories(sak_lzfse_shim SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lzfse/src
)

add_library(sak_lzfse STATIC
    third_party/lzfse/src/lzfse_decode.c
    third_party/lzfse/src/lzfse_decode_base.c
    third_party/lzfse/src/lzfse_encode.c
    third_party/lzfse/src/lzfse_encode_base.c
    third_party/lzfse/src/lzfse_fse.c
    third_party/lzfse/src/lzvn_decode_base.c
    third_party/lzfse/src/lzvn_encode_base.c
    $<TARGET_OBJECTS:sak_lzfse_shim>
)
target_include_directories(sak_lzfse SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lzfse/src
)
if(MSVC AND CMAKE_GENERATOR MATCHES "Visual Studio")
    # Native MSBuild metadata selects one warning level per vendor source.
    # A command-line /w after Visual Studio's default /W1 emits D9025 even
    # when the project's /W4 is excluded from this target.
    get_target_property(_sak_lzfse_sources sak_lzfse SOURCES)
    foreach(_sak_lzfse_source IN LISTS _sak_lzfse_sources)
        if(_sak_lzfse_source MATCHES "\\.c$")
            set_source_files_properties("${_sak_lzfse_source}" PROPERTIES
                VS_SETTINGS "WarningLevel=TurnOffAllWarnings")
        endif()
    endforeach()
elseif(MSVC)
    target_compile_options(sak_lzfse PRIVATE /w)
endif()

# ============================================================================
# Vendored Monocypher 4.0.3 (CC0 / BSD-2) for Ed25519 signature checks
# ============================================================================

# The download library checks vendors' OpenPGP signatures (src/core/openpgp_*.cpp). RSA goes
# through Windows CNG; EdDSA on Ed25519 (Arch Linux's and Tails' signing keys) has no CNG
# provider, so it goes through Monocypher's crypto_ed25519_check. Provenance and hashes:
# THIRD_PARTY_LICENSES.md, "Monocypher".
add_library(sak_monocypher STATIC
    third_party/monocypher/src/monocypher.c
    third_party/monocypher/src/optional/monocypher-ed25519.c
)
target_include_directories(sak_monocypher SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher/src/optional
)
if(MSVC AND CMAKE_GENERATOR MATCHES "Visual Studio")
    get_target_property(_sak_monocypher_sources sak_monocypher SOURCES)
    foreach(_sak_monocypher_source IN LISTS _sak_monocypher_sources)
        set_source_files_properties("${_sak_monocypher_source}" PROPERTIES
            VS_SETTINGS "WarningLevel=TurnOffAllWarnings")
    endforeach()
elseif(MSVC)
    target_compile_options(sak_monocypher PRIVATE /w)
endif()

# One compiled Job owner. sak_foundation archives it beside ProcessRunner, and the test suite
# links it directly into any target that still compiles process_runner.cpp itself.
# The Qt-private pipe implementation must be compiled exactly once per binary;
# linking this object target avoids duplicating it into every test source list.
add_library(sak_windows_process_job OBJECT
    src/core/windows_process_job.cpp
    include/sak/windows_process_job.h
)
target_include_directories(sak_windows_process_job PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(sak_windows_process_job PRIVATE
    Qt6::Core Qt6::CorePrivate
)
target_compile_definitions(sak_windows_process_job PRIVATE QT_NO_KEYWORDS)

# ============================================================================
# Product libraries -- each first-party source is compiled once, here
# ============================================================================
#
# The application, the elevated helper, the writer CLIs and the test suite all link these static
# libraries. A linker takes only the objects a binary references, so linking a library is not a
# request for everything in it. sak_add_product_library gives each moc'd header its own object for
# the same reason (see cmake/SakProductLibrary.cmake). Qt resource files stay on the executables:
# an archived rcc object registers its resources from a static initializer nothing references,
# and the linker would drop it.
include(SakProductLibrary)
include(SakWebHost)

# Where each configuration's tests are written (tests/CMakeLists.txt) and, under a single-config
# generator, the web host's DLLs too (sak_web_host_dll): one rule, so a test and the DLL it
# imports cannot land in different folders. Under a multi-config generator each is build/<config>,
# beside that configuration's sak_utility.exe. Under a single-config generator (Ninja: the
# clang-cl coverage tree) RelWithDebInfo is the build folder itself, where that generator writes
# sak_utility.exe; tests/CMakeLists.txt says why.
get_property(SAK_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
set(SAK_MAIN_OUTPUT_DIR "${CMAKE_BINARY_DIR}/Release")
set(SAK_DEBUG_OUTPUT_DIR "${CMAKE_BINARY_DIR}/Debug")
if(SAK_MULTI_CONFIG)
    set(SAK_RELWITHDEBINFO_OUTPUT_DIR "${CMAKE_BINARY_DIR}/RelWithDebInfo")
else()
    set(SAK_RELWITHDEBINFO_OUTPUT_DIR "${CMAKE_BINARY_DIR}")
endif()

sak_add_product_library(sak_foundation ${SAK_FOUNDATION_SOURCES})
target_link_libraries(sak_foundation
    PUBLIC
        Qt6::Core
        ${PLATFORM_LIBS}
    PRIVATE
        # The Job owner's objects are archived into this library, so ProcessRunner and the Job it
        # owns always arrive together.
        sak_windows_process_job
)

sak_add_product_library(sak_partition_fs ${SAK_PARTITION_FS_SOURCES})
target_link_libraries(sak_partition_fs
    PUBLIC
        sak_foundation
        Qt6::Core
        # The gzip, bzip2 and xz decompressor headers include their codec's own header.
        ZLIB::ZLIB
        BZip2::BZip2
        LibLZMA::LibLZMA
    PRIVATE
        sak_lzfse
)

sak_add_product_library(sak_core
    ${SAK_CORE_SOURCES}
    ${SAK_THREADING_SOURCES}
    ${SAK_QUICK_ACTIONS_SOURCES}
)
target_link_libraries(sak_core
    PUBLIC
        sak_partition_fs
        sak_foundation
        Qt6::Core
        Qt6::Gui
        Qt6::Concurrent
        Qt6::Network
        Qt6::Xml
        Threads::Threads
    PRIVATE
        # QZipReader/QZipWriter (explorer zip compress/extract) live in QtCore's
        # private headers; no third-party archive library is vendored for this.
        Qt6::CorePrivate
        # Ed25519 for the download library's signature checks (openpgp_verify.cpp).
        sak_monocypher
)

# The download library (catalog and the vendors' pinned signing keys) is compiled into sak_core,
# so the program and every test that links sak_core read the same embedded copy.
qt_add_resources(sak_core "sak_image_catalog"
    PREFIX "/image_catalog"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog"
    FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/catalog.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/arch-pierre-schmitz.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/debian-cd.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/drbl-project.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/fedora-44.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/fedora-45.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/fedora-46.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/kali-2025.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/linuxmint-iso.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/opensuse.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/opnsense-26.7.pem"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/popos-iso.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/proxmox-bookworm.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/proxmox-trixie.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/raspberrypi-downloads.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/steven-shiau.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/systemrescue-fdupoux.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/tails.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/truenas-ix-secteam.asc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/image_catalog/keys/ubuntu-cdimage-2012.asc")

sak_add_product_library(sak_flow_placeholders ${SAK_FLOW_PLACEHOLDER_SOURCES})
target_link_libraries(sak_flow_placeholders
    PUBLIC
        Qt6::Core
)

sak_add_product_library(sak_secret_redaction ${SAK_SECRET_REDACTION_SOURCES})
target_link_libraries(sak_secret_redaction
    PUBLIC
        Qt6::Core
)

sak_add_product_library(sak_html_scanner ${SAK_HTML_SCANNER_SOURCES})
target_link_libraries(sak_html_scanner
    PUBLIC
        Qt6::Core
)
# QtCore and nothing else: the web host's policy DLL and sak_core both link it, and the DLL may
# reach no sak_foundation (sak_assert_web_host_dll_links), QtGui or QtWebEngine through it.
get_target_property(_sak_html_scanner_links sak_html_scanner LINK_LIBRARIES)
if(NOT _sak_html_scanner_links STREQUAL "Qt6::Core")
    message(FATAL_ERROR
        "sak_html_scanner links ${_sak_html_scanner_links}; it links Qt6::Core only, so the web "
        "host's policy DLL and sak_core can share it.")
endif()

sak_add_product_library(sak_win32mcp ${SAK_WIN32MCP_SOURCES})
target_link_libraries(sak_win32mcp
    PUBLIC
        Qt6::Core
        Qt6::Gui
        ${PLATFORM_LIBS}
    PRIVATE
        # The bridge's rendezvous records and saved pages are written without following a link
        # (sak::no_follow): the program's folder and the user's Downloads are folders other
        # processes can write, and the server may run elevated.
        sak_foundation
        # Tool output is redacted with the AI layer's own rules before it reaches the model.
        sak_secret_redaction
        # shcore: GetDpiForMonitor (per-monitor DPI in list_monitors). gdi32/user32: screen
        # capture (BitBlt/PrintWindow/CreateDIBSection) in the desktop-control tools.
        # runtimeobject: WinRT activation (RoGetActivationFactory) for the Windows.Media.Ocr tools.
        shcore
        gdi32
        user32
        runtimeobject
)

sak_add_product_library(sak_ai_core ${SAK_AI_CORE_SOURCES})
# The built-in workflow manifest the app ships, pinned by its SHA-256 for the permission judge:
# a step whose command matches it byte for byte may skip only the uninspectable-command step
# (AiCommandProvenance). The Workflows lane sets the path: the manifest
# scripts/builtin_flow_manifest.py writes, which sak_flow also compiles in beside the built-ins.
set(SAK_BUILTIN_FLOW_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/builtin-manifest.json")
set(SAK_BUILTIN_FLOW_MANIFEST_SHA256 "")
if(SAK_BUILTIN_FLOW_MANIFEST)
    file(SHA256 "${SAK_BUILTIN_FLOW_MANIFEST}" SAK_BUILTIN_FLOW_MANIFEST_SHA256)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SAK_BUILTIN_FLOW_MANIFEST}")
endif()
target_compile_definitions(sak_ai_core PRIVATE
    "SAK_BUILTIN_FLOW_MANIFEST_SHA256=\"${SAK_BUILTIN_FLOW_MANIFEST_SHA256}\"")
target_link_libraries(sak_ai_core
    PUBLIC
        # The old chat workflow path's placeholders (sak/ai/ai_workflow_placeholders.h forwards
        # to them) until phase F.
        sak_flow_placeholders
        sak_secret_redaction
        sak_core
        Qt6::Core
        Qt6::Concurrent
        Qt6::Network
    PRIVATE
        # The MCP stdio session reads QProcess's private state through QtCore's private headers.
        Qt6::CorePrivate
        # web_fetch reduces an HTML page to text with the one tag scanner for untrusted html.
        sak_html_scanner
)

sak_add_product_library(sak_flow ${SAK_FLOW_SOURCES})
target_link_libraries(sak_flow
    PUBLIC
        # The linter classifies commands and checks shell templates with the assistant's own
        # pure policy functions, so a workflow and a chat request are judged by one rule set.
        sak_ai_core
        # A step's ${key} placeholders: filled by flow_substitution, proved safe by the linter.
        sak_flow_placeholders
        sak_core
        sak_foundation
        Qt6::Core
)
# The built-in QC filters (and, with them, the built-in workflows and parts) are compiled in, so
# they are signed with the program and read-only.
qt_add_resources(sak_flow "sak_flow_builtins"
    PREFIX "/flows"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows"
    FILES
        "${SAK_BUILTIN_FLOW_MANIFEST}"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/qc/filters.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/approved-bloatware-adware-removal.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/audio-device-troubleshooting.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/browser-issue-cleanup.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/bsod-investigation.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/build-offline-deployment-bundle.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/clean-uninstall.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/customer-intake.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/data-migration-old-to-new.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/disk-space-cleanup-triage.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/download-offline-installer.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/drive-health-deep-check.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/driver-device-troubleshooting.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/email-data-migration.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/failing-drive-data-rescue.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/full-pc-health-check.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/install-app-now.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/laptop-battery-health.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/malware-virus-removal.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/network-connectivity-repair.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/new-pc-setup-handover.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/pc-cleanup-bloatware-adware.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/pc-decommission-wipe.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/pre-repair-data-backup.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/printer-troubleshooting.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/security-advisory-check.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/slow-pc-diagnosis.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/startup-performance-triage.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/system-file-repair.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/technician-service-report.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/technician-tool-assisted-task.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/time-sync-repair.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/user-profile-login-repair.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/windows-activation-check.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/windows-search-index-repair.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/flows/windows-update-repair.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-baseline-report.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-bitlocker-key.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-cleanup-downloads.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-customer-report.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-evidence-hash.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-restore-point.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/flows/store/parts/part-verify-defender.json")

sak_add_product_library(sak_gui ${SAK_GUI_SOURCES})
target_link_libraries(sak_gui
    PUBLIC
        # The Workflows tab shows and changes the technician's workflows through sak_flow.
        sak_flow
        sak_ai_core
        sak_win32mcp
        sak_core
        sak_web_host_policy
        Qt6::Widgets
    PRIVATE
        Qt6::WidgetsPrivate
)
# main_window.h lays the window out differently with and without the assistant, so every
# translation unit that includes it has to see the same value: PUBLIC, not PRIVATE.
target_compile_definitions(sak_gui PUBLIC
    SAK_ENABLE_AI_ASSISTANT=$<BOOL:${SAK_ENABLE_AI_ASSISTANT}>
)
target_include_directories(sak_gui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/qrcodegen
)

# The web host (docs/WEB_HOST_PLAN.md section 1, R5): two DLLs (cmake/SakWebHost.cmake). The
# policy DLL is linked normally by the program, which prepares the process from main(); it loads
# no QtWebEngine. The glue is delay-loaded by every module that takes it (sak_link_web_host, or
# sak_web_host_delayload through a static library), so nothing of QtWebEngine is in the program's
# start-up.
sak_add_product_library(sak_web_host_policy SHARED ${SAK_WEB_HOST_POLICY_SOURCES})
sak_web_host_dll(sak_web_host_policy SAK_WEB_HOST_POLICY_BUILDING)
target_link_libraries(sak_web_host_policy
    PUBLIC
        Qt6::Core
    PRIVATE
        # (b) reads an inlined image's real type and pixel count from its header (QImageReader).
        Qt6::Gui
        # The bridge refuses a key that names a secret and redacts what it sends, with the same
        # catalog as the rest of the program (a pure catalog: its copy here holds no state).
        sak_secret_redaction
        # Content html is cleaned and reduced to text by the shared scanner (no state).
        sak_html_scanner
)

# QtWebEngine is opt-in until W3 adds it to CI's Qt: ON requires Qt WebEngine and Qt WebChannel in
# CMAKE_PREFIX_PATH's Qt and refuses to configure without them; OFF builds no glue and registers
# no page test. With Qt 6.12.0's published WebEngine the glue links but no program that loads it
# starts (W-S1); the page tests carry the web-runtime label, which no CI tier runs, until W0.
option(SAK_WEB_HOST "Build the QtWebEngine web host and its page tests (needs Qt WebEngine)" OFF)
if(SAK_WEB_HOST)
    find_package(Qt6 6.11 REQUIRED COMPONENTS WebEngineCore WebEngineWidgets WebChannel)
    sak_add_product_library(sak_web_host SHARED ${SAK_WEB_HOST_SOURCES})
    sak_web_host_dll(sak_web_host SAK_WEB_HOST_BUILDING)
    # The program's folders and log come through WebHostServices; nothing first-party with state
    # of its own is linked (sak_assert_web_host_dll_links below).
    target_link_libraries(sak_web_host
        PUBLIC
            sak_web_host_policy
            Qt6::Widgets
            Qt6::WebEngineCore
            Qt6::WebEngineWidgets
            Qt6::WebChannel
    )
    sak_add_product_library(sak_web_host_loader ${SAK_WEB_HOST_LOADER_SOURCES})
    target_link_libraries(sak_web_host_loader
        PUBLIC
            sak_web_host_policy
            Qt6::Core
        PRIVATE
            # webHostServices: the working directories and the log the glue is handed.
            sak_foundation
            # webHostAvailability: __HrLoadAllImportsForDll, the delay-load helper's own.
            delayimp
    )
    sak_assert_web_host_dll_links(sak_web_host)
    # How a module takes the glue (cmake/SakWebHost.cmake): sak_link_web_host(<program or DLL>),
    # or target_link_libraries(<static library> PUBLIC sak_web_host_delayload).
    sak_add_web_host_delayload()
    # sak_gui makes views (the chat view, the Workflows canvas, the email preview), so it takes the
    # glue as a usage requirement (the one link line is below, with the canvas and the preview):
    # every program and test that links it delay-loads sak_web_host.dll. A page suite that spies on
    # a WebHostView signal or reads its staticMetaObject calls sak_web_host_import_normally.
    # The chat view bound to the real web host: only where the glue exists.
    target_sources(sak_gui PRIVATE
        src/gui/ai_chat/ai_chat_web_view_factory.cpp
        include/sak/ai_chat/ai_chat_web_view_factory.h)
endif()
sak_assert_web_host_dll_links(sak_web_host_policy)

# The Workflows canvas (src/gui/flow_web_canvas.cpp is its one adapter to the web host). Its
# bridge is a WebHostBridge, so sak_gui always has the policy library; only with SAK_WEB_HOST does
# the adapter make a view and the canvas page (resources/web_flows.qrc) ship. Without it the tab
# shows its native outline and the application loads no QtWebEngine.
#
# With it, the adapter calls the loader (webHostAvailability, webHostServices) and the glue's one
# function (createWebHostView). sak_gui is a static library, so it takes the glue as a usage
# requirement, sak_web_host_delayload PUBLIC (cmake/SakWebHost.cmake): every program and test
# that links sak_gui then delay-loads sak_web_host.dll and compiles the loader in, and nothing of
# QtWebEngine loads before the Workflows page asks webHostAvailability().
#
# The email preview's one door to the UNTRUSTED view is email_preview_view_adapter.cpp: it asks
# the loader (webHostAvailability, webHostServices) and calls the glue's one function
# (createWebHostView) through the same usage requirement, and nothing of QtWebEngine loads before
# the first HTML message asks webHostAvailability().
#
# The chat view's bridge, protocol and theme are the policy DLL's too (WebHostBridge, the theme
# variables); it loads no QtWebEngine, so sak_gui links it in every build.
target_link_libraries(sak_gui PUBLIC sak_web_host_policy)
target_compile_definitions(sak_gui PRIVATE SAK_WEB_HOST_ENABLED=$<BOOL:${SAK_WEB_HOST}>)
if(SAK_WEB_HOST)
    target_link_libraries(sak_gui PUBLIC sak_web_host_delayload)
    # The Workflows canvas page; the chat UI bundle (resources/web/chat, qrc:/web/chat/) and,
    # beside it, S.A.K.'s app icon for the chat's brand mark (qrc:/ai_chat/sak_mark.ico). Only a
    # program with the glue loads them.
    list(APPEND SAK_PRODUCT_QRC_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/web_flows.qrc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/web_chat.qrc"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/ai_chat_mark.qrc")
    set_source_files_properties(src/gui/email_preview_view_adapter.cpp
        PROPERTIES COMPILE_DEFINITIONS SAK_WEB_HOST)
endif()

# ============================================================================
# Executable Target
# ============================================================================

# The application is its entry point and its resources; everything else is linked from the
# product libraries above.
add_executable(sak_utility ${MAIN_SOURCE} ${RESOURCE_FILES} ${SAK_PRODUCT_QRC_FILES})
sak_add_version_resource(sak_utility "S.A.K. Utility - Swiss Army Knife Utility")

# Enable Qt MOC, UIC, and RCC
set_target_properties(sak_utility PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# Link libraries
target_link_libraries(sak_utility PRIVATE
    sak_gui
    sak_ai_core
    sak_win32mcp
    sak_core
    sak_partition_fs
    sak_foundation
    # main() prepares the web host's process before the QApplication (R6). Linked normally; it
    # loads no QtWebEngine.
    sak_web_host_policy
    Qt6::Core
    Qt6::Widgets
    ${PLATFORM_LIBS}
)
# The workflow canvas's web host (sak_gui's adapter): sak_web_host.dll a DELAY import, loaded
# only when the Workflows tab asks webHostAvailability() after its first paint, so the program
# imports sak_web_host_policy.dll and nothing of QtWebEngine (test_web_host_dll_layout).
if(SAK_WEB_HOST)
    sak_link_web_host(sak_utility)
endif()

# The /NODEFAULTLIB CRT-conflict suppressions that used to sit here (and on
# sak_apfs_writer_cli, sak_hfs_writer_cli, sak_elevated_helper and
# test_ai_assistant_panel_tool_dispatch) are GONE. They existed to silence
# LNK4098 from mixing a static-CRT vcpkg triplet with the dynamic CRT - that is,
# to hide the very hazard the CRT coherence check above now refuses to configure.
# With the app CRT, the vcpkg triplet CRT and Qt all required to agree, there is
# no conflict left to suppress, and telling the linker to drop a CRT it needs is
# not something this build should be doing silently.

# Include directories
target_include_directories(sak_utility PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/include
)

# ============================================================================
# APFS Writer CLI (Partition Manager raw/image apply bridge)
# ============================================================================

add_executable(sak_apfs_writer_cli
    src/tools/sak_apfs_writer_cli.cpp
)
sak_add_version_resource(sak_apfs_writer_cli "S.A.K. Utility - APFS Writer")

set_target_properties(sak_apfs_writer_cli PROPERTIES
    AUTOMOC ON
    WIN32_EXECUTABLE FALSE
)

target_include_directories(sak_apfs_writer_cli PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/include
)

target_link_libraries(sak_apfs_writer_cli PRIVATE
    Qt6::Core
    sak_partition_fs
    ${PLATFORM_LIBS}
)

target_compile_definitions(sak_apfs_writer_cli PRIVATE
    QT_NO_KEYWORDS
    QT_DEPRECATED_WARNINGS
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
)

add_dependencies(sak_utility sak_apfs_writer_cli)

# ============================================================================
# HFS Writer CLI (Partition Manager image-only HFS apply bridge)
# ============================================================================

add_executable(sak_hfs_writer_cli
    src/tools/sak_hfs_writer_cli.cpp
)
sak_add_version_resource(sak_hfs_writer_cli "S.A.K. Utility - HFS+ Writer")

set_target_properties(sak_hfs_writer_cli PROPERTIES
    AUTOMOC ON
    WIN32_EXECUTABLE FALSE
)

target_include_directories(sak_hfs_writer_cli PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/include
)

target_link_libraries(sak_hfs_writer_cli PRIVATE
    Qt6::Core
    sak_partition_fs
    ${PLATFORM_LIBS}
)

target_compile_definitions(sak_hfs_writer_cli PRIVATE
    QT_NO_KEYWORDS
    QT_DEPRECATED_WARNINGS
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
)

add_dependencies(sak_utility sak_hfs_writer_cli)

# ============================================================================
# Native win32 MCP server (assistant computer + browser control)
# ============================================================================
# Formerly a standalone sak_win32_mcp.exe; now FOLDED into the app binary (its sources
# are compiled into sak_utility above and its entry points dispatched from main()). One
# binary serves GUI, the MCP server (SAK_WIN32_MCP_MODE env), and the Chrome native host
# (chrome-extension:// origin) -- so there is a single executable to ship and sign.

# ============================================================================
# Elevated Helper Executable (Phase 2 -- per-task elevation)
# ============================================================================

# Helper entry point; the IPC layer, the task dispatcher and the four elevated actions it
# runs come from sak_core.
set(HELPER_SOURCES
    src/elevated/elevated_helper_main.cpp
)

# Resource file for embedding the requireAdministrator manifest
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/sak_elevated_helper.manifest"
    "${CMAKE_CURRENT_BINARY_DIR}/sak_elevated_helper.manifest"
    COPYONLY
)

# Generate a minimal .rc that embeds the manifest
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sak_elevated_helper.rc"
    "#include <winuser.h>\nCREATEPROCESS_MANIFEST_RESOURCE_ID RT_MANIFEST \"sak_elevated_helper.manifest\"\n"
)

add_executable(sak_elevated_helper
    ${HELPER_SOURCES}
    "${CMAKE_CURRENT_BINARY_DIR}/sak_elevated_helper.rc"
)
# The name the UAC prompt shows for the helper (it showed "sak_elevated_helper.exe").
sak_add_version_resource(sak_elevated_helper "S.A.K. Utility - Elevated Helper")

set_target_properties(sak_elevated_helper PROPERTIES
    AUTOMOC ON
    WIN32_EXECUTABLE FALSE
)

target_include_directories(sak_elevated_helper PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/include
)

target_link_libraries(sak_elevated_helper PRIVATE
    Qt6::Core
    Qt6::Gui
    sak_core
    sak_foundation
    Threads::Threads
    ${PLATFORM_LIBS}
)

target_compile_definitions(sak_elevated_helper PRIVATE
    QT_NO_KEYWORDS
    QT_DEPRECATED_WARNINGS
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
)

# Suppress linker-generated manifest -- we embed via RC
if(MSVC)
    set_target_properties(sak_elevated_helper PROPERTIES
        LINK_FLAGS "/MANIFEST:NO"
    )
endif()

# Security brief 4c: the programs that run as administrator resolve their own imports only from
# their folder and System32 (/DEPENDENTLOADFLAG:0x1000, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS). Measured
# 2026-11-11 with a two-file stand-in: a DLL found only on PATH or in the current folder no longer
# loads (STATUS_DLL_NOT_FOUND) and one beside the program still does. What the elevated process
# loads later is covered by its SetDefaultDllDirectories call. link.exe and lld-link both take it.
if(MSVC)
    foreach(_sak_elevated_program sak_utility sak_elevated_helper sak_apfs_writer_cli
            sak_hfs_writer_cli)
        target_link_options(${_sak_elevated_program} PRIVATE /DEPENDENTLOADFLAG:0x1000)
    endforeach()
endif()

# Copy helper to main output directory so they sit side-by-side
add_custom_command(TARGET sak_elevated_helper POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:sak_elevated_helper>
        $<TARGET_FILE_DIR:sak_utility>/sak_elevated_helper.exe
    COMMENT "Copying elevated helper next to sak_utility"
)
add_dependencies(sak_utility sak_elevated_helper)

# Check for bundled smartmontools (required for SMART diagnostics)
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/smartmontools/smartctl.exe")
    message(FATAL_ERROR "smartmontools not found! SMART disk diagnostics will be unavailable.\n"
                        "Run 'powershell -File scripts/bundle_smartmontools.ps1' to bundle smartctl.exe.")
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/uup/aria2c.exe")
    message(FATAL_ERROR "aria2c not found! ISO downloads will be unavailable.\n"
                        "Run 'powershell -File scripts/bundle_uup_tools.ps1' to bundle UUP tools.")
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/uup/uupmc/UUPMediaConverter.exe")
    message(FATAL_ERROR "UUP Media Creator not found! UUP-to-ISO conversion will be unavailable.\n"
                        "Run 'powershell -File scripts/bundle_uup_tools.ps1' to bundle UUP tools.")
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/iperf3/iperf3.exe")
    message(FATAL_ERROR "iPerf3 not found! LAN bandwidth testing will be unavailable.\n"
                        "Run 'powershell -File scripts/bundle_iperf3.ps1' to bundle iperf3.exe.")
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/chocolatey/choco.exe")
    message(FATAL_ERROR "Chocolatey not found! App installation features will be unavailable.\n"
                        "Run 'powershell -File scripts/bundle_chocolatey.ps1' to bundle choco.exe.")
endif()

# The win32 desktop/browser automation provider is now the native sak_win32_mcp target
# (built below), not a bundled external binary, so nothing to require here.

# The shared browser-control extension (chrome-control-mcp's, which serves S.A.K. too) is vendored
# in browser/shared-extension and pinned by browser/shared-extension.lock.json. The release ships it
# as the browser-extension folder, the unpacked build a technician loads by hand when Chrome cannot
# install the Chrome Web Store copy. Re-vendor with browser/vendor-shared-extension.ps1; never edit.
foreach(_sak_shared_extension_input
        "browser/shared-extension/manifest.json" "browser/shared-extension.lock.json")
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_sak_shared_extension_input}")
        message(FATAL_ERROR "${_sak_shared_extension_input} not found. Restore it from git or "
                            "re-vendor with 'pwsh -File browser/vendor-shared-extension.ps1'.")
    endif()
endforeach()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/filesystem/manifest.json")
    message(FATAL_ERROR "Partition filesystem tool manifest not bundled. "
                        "tools/filesystem/manifest.json is required even when no non-native "
                        "filesystem tools are approved yet.")
endif()

# Copy embedded tools directory to output
add_custom_command(TARGET sak_utility POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        "-DSAK_TOOLS_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tools"
        "-DSAK_TOOLS_DESTINATION=$<TARGET_FILE_DIR:sak_utility>/tools"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_tools_bundle.cmake"
    COMMENT "Copying bundled tools to output directory"
    VERBATIM
)

# The assistant's provider policy (resources/ai/providers/providers.json) is compiled into the
# executable through resources/ai.qrc, and that embedded copy is the only one it reads, so no
# data/ai folder is staged beside the exe.

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/sak_splash.png")
    add_custom_command(TARGET sak_utility POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/sak_splash.png"
            "$<TARGET_FILE_DIR:sak_utility>/sak_splash.png"
        COMMENT "Copying splash image to output directory"
    )
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon.ico")
    add_custom_command(TARGET sak_utility POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon.ico"
            "$<TARGET_FILE_DIR:sak_utility>/icon.ico"
        COMMENT "Copying icon to output directory"
    )
endif()

# The shared browser extension, verified against its lock and staged beside the exe as
# browser-extension (the folder the panel's manual install points Chrome at). An always-run
# target, so a re-vendored build reaches the output directory without waiting for a relink; the
# script fails the build on a file the lock does not name, a missing file, a SHA-256 that is not
# the lock's, or anything that looks like a private key, and checks the staged copy again.
add_custom_target(sak_stage_browser_extension ALL
    COMMAND ${CMAKE_COMMAND}
        "-DSAK_SHARED_EXTENSION_DIR=${CMAKE_CURRENT_SOURCE_DIR}/browser/shared-extension"
        "-DSAK_SHARED_EXTENSION_LOCK=${CMAKE_CURRENT_SOURCE_DIR}/browser/shared-extension.lock.json"
        "-DSAK_SHARED_EXTENSION_DESTINATION=$<TARGET_FILE_DIR:sak_utility>/browser-extension"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/verify_shared_extension.cmake"
    COMMENT "Verifying and staging the shared browser extension to the output directory"
    VERBATIM
)
add_dependencies(sak_stage_browser_extension sak_utility)

# Compile definitions
target_compile_definitions(sak_utility PRIVATE
    QT_NO_KEYWORDS          # Avoid Qt keyword conflicts
    QT_DEPRECATED_WARNINGS  # Warn about deprecated Qt features
    QT_DISABLE_DEPRECATED_BEFORE=0x060000  # Disable deprecated Qt APIs
)

# Icon bootstrap from the parent directory (see the two uses below).
option(SAK_IMPORT_PARENT_ICON
    "Overwrite the tracked resources/ icon with ../icon.ico during configure" OFF)

# Windows-specific settings
# Set Windows subsystem. This has to be per-configuration, not
# "if(CMAKE_BUILD_TYPE STREQUAL Release)": under the Visual Studio
# multi-config generator CMAKE_BUILD_TYPE is empty and gets FORCEd to
# Release at the top of this file, so that test was true even for a
# --config Debug build and Debug lost its console. WIN32_EXECUTABLE accepts
# generator expressions, which are evaluated per configuration.
set_target_properties(sak_utility PROPERTIES
    WIN32_EXECUTABLE $<NOT:$<CONFIG:Debug>>
)

# Manifest is embedded via the RC file; suppress linker-generated manifest to avoid conflict
if(MSVC)
    set_target_properties(sak_utility PROPERTIES
        LINK_FLAGS "/MANIFEST:NO"
    )
endif()

# Icon bootstrap from the parent directory. resources/icon.ico is tracked, so
# importing it unconditionally let an UNTRACKED file one level above the
# repository root overwrite a committed resource during configure - the build
# output would depend on whatever happens to sit outside the checkout. Keep
# the bootstrap for a tree that has no icon yet, and require an explicit
# opt-in to replace one that does.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../icon.ico"
   AND (SAK_IMPORT_PARENT_ICON OR NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon.ico"))
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/../icon.ico"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon.ico"
        COPYONLY
    )
    message(STATUS "Icon:               imported from ../icon.ico into resources/")
endif()

# ============================================================================
# Testing
# ============================================================================

option(BUILD_TESTING "Build tests" ON)

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

# ============================================================================
# Packaging
# ============================================================================

# There is no CMake install route: scripts/stage_portable_release.ps1 assembles the one package
# (release.yml), deploying Qt through scripts/deploy_qt_runtime.ps1 from the Qt installation
# configured here. What follows makes the BUILD directory runnable for tests and development.

# Qt deployment
# Use windeployqt. Without it the output directory holds an executable that
# cannot start (no Qt DLLs, no platform plugin), so a missing windeployqt is
# a broken package, not a degraded one - fail configure instead of leaving a
# build that only appears to have produced something shippable.
find_program(WINDEPLOYQT windeployqt HINTS "${Qt6_DIR}/../../../bin")
if(NOT WINDEPLOYQT)
    message(FATAL_ERROR
        "windeployqt was not found (searched PATH and '${Qt6_DIR}/../../../bin'). It is "
        "required to place the Qt runtime and platform plugins beside sak_utility.exe; "
        "without it the build tree cannot run and the package cannot be staged. Add the Qt bin directory to "
        "PATH or pass -DCMAKE_PREFIX_PATH pointing at the Qt installation.")
endif()
# No --release/--debug here on purpose: windeployqt reads the binary and
# deploys the matching Qt build. Hard-coding --release deployed release Qt
# DLLs next to a --config Debug executable, which links the debug ones.
add_custom_command(TARGET sak_utility POST_BUILD
    COMMAND ${WINDEPLOYQT} --no-translations --no-compiler-runtime $<TARGET_FILE:sak_utility>
    COMMENT "Running windeployqt..."
)

# Bundle dynamic vcpkg runtime DLLs when using a dynamic triplet.
# Each group lists the accepted file names for ONE library, separated by "|":
# vcpkg has renamed these across versions and the alias that exists is the
# one to ship.
set(SAK_VCPKG_RUNTIME_DLL_GROUPS
    "z.dll|zlib1.dll"
    "bz2.dll|libbz2.dll"
    "liblzma.dll|lzma.dll"
)
# A triplet whose name contains "-static" supplies static libraries, so there
# is no DLL to bundle and nothing to check. Any other triplet supplies import
# libraries, and then the DLLs are load-bearing: shipping without them
# produces an exe that dies at load time on the customer's PC.
if(DEFINED VCPKG_TARGET_TRIPLET AND NOT "${VCPKG_TARGET_TRIPLET}" MATCHES "-static")
    set(_sak_vcpkg_dlls_required TRUE)
else()
    set(_sak_vcpkg_dlls_required FALSE)
endif()
if(_sak_vcpkg_dlls_required AND NOT DEFINED VCPKG_INSTALLED_DIR)
    message(FATAL_ERROR
        "vcpkg triplet '${VCPKG_TARGET_TRIPLET}' supplies shared libraries but "
        "VCPKG_INSTALLED_DIR is not set, so zlib/bzip2/liblzma DLLs cannot be located "
        "or bundled. Configure with the vcpkg toolchain file so VCPKG_INSTALLED_DIR is "
        "defined, or use a -static triplet.")
endif()
# The same libraries as a Debug build imports them: vcpkg keeps Debug's own DLLs under debug/bin,
# some under other names (zd.dll, bz2d.dll). The programs linked with /DEPENDENTLOADFLAG:0x1000
# below resolve their imports only from their folder and System32, never PATH, so a Debug build
# that staged only the Release names could not start them. On the 9170b149 nightly the Debug+ASan
# writer CLIs (whose one import not beside them was zd.dll) never ended, their tests running until
# the job's limit, and sak_utility (zd.dll and bz2d.dll) never started: under ctest without
# --interactive-debug-mode 0 a missing import is a Windows error box that waits for an answer.
# Each configuration stages its own; a Release package is unchanged.
set(SAK_VCPKG_DEBUG_RUNTIME_DLL_GROUPS
    "zd.dll|zlibd1.dll|zlibd.dll"
    "bz2d.dll|libbz2d.dll"
    "liblzma.dll|lzmad.dll|lzma.dll"
)
# The programs that resolve their imports only from their own folder, and so need the DLLs staged
# beside them whichever of them is built first.
set(SAK_VCPKG_DLL_STAGED_FOR sak_utility sak_apfs_writer_cli sak_hfs_writer_cli)
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(SAK_VCPKG_BIN "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    set(SAK_VCPKG_DEBUG_BIN "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/bin")
    set(_sak_group_index 0)
    foreach(group ${SAK_VCPKG_RUNTIME_DLL_GROUPS})
        string(REPLACE "|" ";" group_dlls "${group}")
        list(GET SAK_VCPKG_DEBUG_RUNTIME_DLL_GROUPS ${_sak_group_index} _sak_debug_group)
        math(EXPR _sak_group_index "${_sak_group_index} + 1")
        string(REPLACE "|" ";" _sak_debug_dlls "${_sak_debug_group}")
        set(_sak_debug_dll "")
        foreach(_sak_debug_name ${_sak_debug_dlls})
            if(NOT _sak_debug_dll AND EXISTS "${SAK_VCPKG_DEBUG_BIN}/${_sak_debug_name}")
                set(_sak_debug_dll "${SAK_VCPKG_DEBUG_BIN}/${_sak_debug_name}")
            endif()
        endforeach()
        set(group_found FALSE)
        foreach(dll ${group_dlls})
            set(runtime_dll "${SAK_VCPKG_BIN}/${dll}")
            if(EXISTS "${runtime_dll}")
                set(_sak_staged_dll "${runtime_dll}")
                if(_sak_debug_dll)
                    set(_sak_staged_dll "$<IF:$<CONFIG:Debug>,${_sak_debug_dll},${runtime_dll}>")
                endif()
                foreach(_sak_staging_target ${SAK_VCPKG_DLL_STAGED_FOR})
                    add_custom_command(TARGET ${_sak_staging_target} POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_sak_staged_dll}"
                            "$<TARGET_FILE_DIR:${_sak_staging_target}>"
                        COMMENT "Bundling ${dll} (Debug: its debug build) from vcpkg..."
                    )
                endforeach()
                set(group_found TRUE)
            endif()
        endforeach()
        if(_sak_vcpkg_dlls_required AND NOT group_found)
            message(FATAL_ERROR
                "vcpkg triplet '${VCPKG_TARGET_TRIPLET}' is a shared-library triplet but none "
                "of '${group}' was found in '${SAK_VCPKG_BIN}'. The app links that library, so "
                "the package would ship without a DLL it loads at startup. Install the port for "
                "this triplet, or build with -DVCPKG_TARGET_TRIPLET=x64-windows-static-md.")
        endif()
    endforeach()
endif()

# Bundle MSVC runtime DLLs (required by Qt DLLs)
# Find and copy the runtime DLLs to the output directory
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)

# This project is required to build against the dynamic CRT (see the CRT
# coherence gate above), so msvcp140/vcruntime140 are not optional extras -
# the app cannot start without them on a PC that has no VC redistributable
# installed. Neither discovery path is allowed to end in a warning.
if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
    foreach(lib ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
        add_custom_command(TARGET sak_utility POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${lib}"
                "$<TARGET_FILE_DIR:sak_utility>"
            COMMENT "Bundling ${lib}..."
        )
    endforeach()
else()
    # Fallback: manually locate MSVC runtime DLLs across installed VS editions.
    file(GLOB MSVC_VERSIONS
        "C:/Program Files/Microsoft Visual Studio/2022/*/VC/Redist/MSVC/*"
        "C:/Program Files (x86)/Microsoft Visual Studio/2022/*/VC/Redist/MSVC/*"
    )
    list(SORT MSVC_VERSIONS)
    list(REVERSE MSVC_VERSIONS)

    if(NOT MSVC_VERSIONS)
        message(FATAL_ERROR
            "MSVC runtime DLLs could not be located: InstallRequiredSystemLibraries found "
            "none and no VC redistributable directory exists under the Visual Studio 2022 "
            "install. This build links the dynamic CRT, so the packaged app would fail to "
            "start on any PC without the VC++ redistributable. Install the "
            "'C++ 2022 Redistributable MSMs / Redist' component of Visual Studio.")
    endif()

    list(GET MSVC_VERSIONS 0 LATEST_MSVC)
    set(MSVC_DLLS
        "${LATEST_MSVC}/x64/Microsoft.VC143.CRT/msvcp140.dll"
        "${LATEST_MSVC}/x64/Microsoft.VC143.CRT/vcruntime140.dll"
        "${LATEST_MSVC}/x64/Microsoft.VC143.CRT/vcruntime140_1.dll"
    )

    foreach(dll ${MSVC_DLLS})
        if(NOT EXISTS "${dll}")
            message(FATAL_ERROR
                "Required MSVC runtime DLL '${dll}' is missing from the redistributable "
                "directory. Bundling only part of the CRT ships an app that loads on the "
                "build machine and fails on the customer's. Repair the Visual Studio "
                "'Redist' component, or install a toolset whose redistributable is complete.")
        endif()
        add_custom_command(TARGET sak_utility POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${dll}"
                "$<TARGET_FILE_DIR:sak_utility>"
            COMMENT "Bundling ${dll}..."
        )
    endforeach()
endif()

# ============================================================================
# sak_script_types.dll (security brief 4a)
# ============================================================================
# The native types the elevated PowerShell scripts use, compiled here with the .NET Framework 4 C#
# compiler every Windows has (C# 5, what Windows PowerShell 5.1 itself compiles with). The scripts
# used to compile them with Add-Type, which writes source and a DLL into the temporary folder and
# loads that DLL: a window in which another account could change it on a drive with no ACLs. The
# DLL ships beside the program, is verified and held with every program file before an elevation,
# and is pinned below by its SHA-256 for an unsigned build (a release signs it).
find_program(SAK_FRAMEWORK_CSC csc.exe
    PATHS "$ENV{WINDIR}/Microsoft.NET/Framework64/v4.0.30319" NO_DEFAULT_PATH)
if(NOT SAK_FRAMEWORK_CSC)
    message(FATAL_ERROR
        "The .NET Framework 4 C# compiler was not found at "
        "%WINDIR%\\Microsoft.NET\\Framework64\\v4.0.30319\\csc.exe. It is part of Windows; "
        "the elevated scripts' native types are built with it.")
endif()
set(SAK_SCRIPT_TYPES_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/sak_script_types.cs"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/os_migration_native.cs"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/partition_scripts/dynamic_disk_probe.cs")
set(SAK_SCRIPT_TYPES_DLL "${CMAKE_CURRENT_BINARY_DIR}/script_types/sak_script_types.dll")
set(SAK_SCRIPT_TYPES_PIN "${CMAKE_CURRENT_BINARY_DIR}/include/sak/script_types_pin.inc")
file(TO_NATIVE_PATH "${SAK_SCRIPT_TYPES_DLL}" _sak_script_types_native)
# csc reads a leading '/' as an option, so it is given native paths.
set(_sak_script_types_native_sources "")
foreach(_sak_cs IN LISTS SAK_SCRIPT_TYPES_SOURCES)
    file(TO_NATIVE_PATH "${_sak_cs}" _sak_cs_native)
    list(APPEND _sak_script_types_native_sources "${_sak_cs_native}")
endforeach()
add_custom_command(OUTPUT "${SAK_SCRIPT_TYPES_DLL}" "${SAK_SCRIPT_TYPES_PIN}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/script_types"
    COMMAND "${SAK_FRAMEWORK_CSC}" /nologo /noconfig /target:library /optimize+ /warnaserror+
            /reference:System.dll "/out:${_sak_script_types_native}"
            ${_sak_script_types_native_sources}
    COMMAND ${CMAKE_COMMAND} -DSAK_FILE=${SAK_SCRIPT_TYPES_DLL} -DSAK_OUTPUT=${SAK_SCRIPT_TYPES_PIN}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/script_types_pin.cmake"
    DEPENDS ${SAK_SCRIPT_TYPES_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/script_types_pin.cmake"
    COMMENT "Building sak_script_types.dll"
    VERBATIM)
add_custom_target(sak_script_types DEPENDS "${SAK_SCRIPT_TYPES_DLL}" "${SAK_SCRIPT_TYPES_PIN}")
add_dependencies(sak_foundation sak_script_types)
set_source_files_properties(src/core/program_integrity.cpp PROPERTIES
    OBJECT_DEPENDS "${SAK_SCRIPT_TYPES_PIN}")

# The web host's DLLs (R5), pinned the same way by the SHA-256 of the DLLs this build linked, per
# configuration (cmake/web_host_pin.cmake). Neither DLL links sak_foundation
# (sak_assert_web_host_dll_links), so program_integrity can wait for them without a cycle; the
# compiler's own include tracking rebuilds program_integrity.cpp when a pin changes.
set(SAK_WEB_HOST_PIN "${CMAKE_CURRENT_BINARY_DIR}/include/$<CONFIG>/sak/web_host_pin.inc")
set(_sak_web_host_pin_args "-DSAK_POLICY_DLL=$<TARGET_FILE:sak_web_host_policy>")
set(_sak_web_host_pin_depends sak_web_host_policy)
if(TARGET sak_web_host)
    list(APPEND _sak_web_host_pin_args "-DSAK_GLUE_DLL=$<TARGET_FILE:sak_web_host>")
    list(APPEND _sak_web_host_pin_depends sak_web_host)
endif()
add_custom_command(OUTPUT "${SAK_WEB_HOST_PIN}"
    COMMAND ${CMAKE_COMMAND} ${_sak_web_host_pin_args} "-DSAK_OUTPUT=${SAK_WEB_HOST_PIN}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/web_host_pin.cmake"
    DEPENDS ${_sak_web_host_pin_depends} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/web_host_pin.cmake"
    COMMENT "Pinning the web host DLLs"
    VERBATIM)
add_custom_target(sak_web_host_pins DEPENDS "${SAK_WEB_HOST_PIN}")
add_dependencies(sak_foundation sak_web_host_pins)
target_include_directories(sak_foundation PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/include/$<CONFIG>")
add_custom_command(TARGET sak_utility POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SAK_SCRIPT_TYPES_DLL}"
        "$<TARGET_FILE_DIR:sak_utility>/sak_script_types.dll"
    COMMENT "Copying sak_script_types.dll next to sak_utility")

# ============================================================================
# Program-file manifest (security brief 4c; cmake/program_manifest.cmake)
# ============================================================================
# The Qt, MSVC runtime, vcpkg and bundled-tool files this build ships, by path and SHA-256, compiled
# into the program so an elevation can tell them from a file planted beside them.
if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
    list(GET CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS 0 _sak_first_runtime)
    get_filename_component(_sak_vc_runtime_dir "${_sak_first_runtime}" DIRECTORY)
else()
    set(_sak_vc_runtime_dir "${LATEST_MSVC}/x64/Microsoft.VC143.CRT")
endif()
get_target_property(_sak_qt_core_dll Qt6::Core IMPORTED_LOCATION_RELEASE)
get_filename_component(_sak_qt_bin_dir "${_sak_qt_core_dll}" DIRECTORY)
# A Debug build pins what it puts beside its programs instead: vcpkg's Debug DLLs (staged above)
# and, with ENABLE_ASAN, the AddressSanitizer runtime. The Debug+ASan nightly on 9170b149 found
# test_program_integrity's audit and shipped-file checks refusing those.
set(_sak_manifest_debug_files "")
if(MSVC AND ENABLE_ASAN)
    list(APPEND _sak_manifest_debug_files "${SAK_ASAN_RUNTIME}")
endif()
# With the web host, Qt WebEngine's helper and Chromium's data are pinned too (W3).
set(_sak_manifest_webengine "")
if(SAK_WEB_HOST)
    set(_sak_manifest_webengine QT_WEBENGINE "${QT6_INSTALL_PREFIX}")
endif()
include(cmake/program_manifest.cmake)
sak_write_program_manifest("${CMAKE_CURRENT_BINARY_DIR}/include/sak/program_manifest.inc"
    QT_BIN "${_sak_qt_bin_dir}"
    QT_PLUGINS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}"
    VC_RUNTIME "${_sak_vc_runtime_dir}"
    VCPKG_BIN "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
    DEBUG_VCPKG_BIN "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/bin"
    DEBUG_FILES ${_sak_manifest_debug_files}
    ${_sak_manifest_webengine}
    TOOLS "${CMAKE_CURRENT_SOURCE_DIR}/tools")

# ============================================================================
# Code Signing (Azure Trusted Signing)
# ============================================================================

option(SAK_CODE_SIGN "Sign the executable after build using Azure Trusted Signing" OFF)

if(SAK_CODE_SIGN)
    find_program(POWERSHELL_EXE pwsh HINTS "$ENV{ProgramFiles}/PowerShell/7")
    if(NOT POWERSHELL_EXE)
        find_program(POWERSHELL_EXE powershell)
    endif()

    set(SIGN_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sign-exe.ps1")
    # Signing was asked for explicitly. Warning and then producing unsigned
    # binaries is the worst outcome available: the release looks signed to
    # whoever read the option and is not.
    if(NOT POWERSHELL_EXE)
        message(FATAL_ERROR
            "SAK_CODE_SIGN is ON but neither pwsh nor powershell was found, so nothing can be "
            "signed. Install PowerShell 7, or configure with -DSAK_CODE_SIGN=OFF.")
    endif()
    if(NOT EXISTS "${SIGN_SCRIPT}")
        message(FATAL_ERROR
            "SAK_CODE_SIGN is ON but the signing script '${SIGN_SCRIPT}' does not exist. "
            "Restore it from git, or configure with -DSAK_CODE_SIGN=OFF.")
    endif()

    # Every executable that ships gets signed, not just the GUI. The elevated
    # helper is the one that runs as administrator, and the two writer CLIs are
    # the ones that mutate raw disks -- exactly the binaries a customer machine
    # has the most reason to check the signature of.
    set(SAK_SIGN_TARGETS sak_utility sak_apfs_writer_cli sak_hfs_writer_cli sak_elevated_helper)
    foreach(sign_target ${SAK_SIGN_TARGETS})
        add_custom_command(TARGET ${sign_target} POST_BUILD
            COMMAND ${POWERSHELL_EXE} -ExecutionPolicy Bypass -File "${SIGN_SCRIPT}"
                -ExePath "$<TARGET_FILE:${sign_target}>"
            COMMENT "Signing ${sign_target} via Azure Trusted Signing..."
            VERBATIM
        )
    endforeach()
    message(STATUS "Code Signing:      ENABLED (Azure Trusted Signing) for ${SAK_SIGN_TARGETS}")
else()
    message(STATUS "Code Signing:      OFF (enable with -DSAK_CODE_SIGN=ON)")
endif()

# ============================================================================
# Static Analysis Integration -- standalone targets
# ============================================================================
#
# Enable during build:   cmake -B build -DENABLE_CLANG_TIDY=ON -DENABLE_CPPCHECK=ON
# Standalone scripts:    python scripts/run_lizard.py
#                        powershell scripts/run_cppcheck.ps1
# Pre-commit hooks:      pre-commit run --all-files
# ---------------------------------------------------------------------------
# Custom analysis targets (run independently of build)
# ---------------------------------------------------------------------------

# Lizard complexity analysis
find_program(LIZARD_EXE lizard HINTS "${CMAKE_CURRENT_SOURCE_DIR}/.venv/Scripts")
if(LIZARD_EXE)
    add_custom_target(lizard
        COMMAND ${LIZARD_EXE}
            -l cpp
            -C10            # CCN threshold (strict)
            -L70            # Function length (hard gate)
            -a5             # Parameter count (strict)
            -w              # Warnings-only output
            -i 0            # Zero tolerance
            -x "*/third_party/*"
            -x "*/3rdparty/*"
            -x "*/build/*"
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/include
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Running Lizard complexity analysis (CCN<=10, length<=70, params<=5)..."
        VERBATIM
    )
endif()

# Standalone analysis target.
#
# This used to announce a "full static analysis suite" while depending on lizard
# alone, and it vanished entirely when lizard was absent - so `--target analyze`
# either ran one tool under a name promising three, or reported an unknown
# target. Both read as "analysis is fine". Say what it runs, always define it,
# and make a missing tool stop the build instead of reporting nothing to fix.
#
# clang-tidy and cppcheck are compiler-integrated here, not standalone: they run
# on every translation unit via -DENABLE_CLANG_TIDY=ON / -DENABLE_CPPCHECK=ON,
# both of which now fail configure when their tool is missing.
find_program(PYTHON_EXE python3 python)
if(LIZARD_EXE)
    add_custom_target(analyze
        COMMENT "Running standalone analysis suite (lizard complexity)..."
        VERBATIM
    )
    add_dependencies(analyze lizard)
else()
    add_custom_target(analyze
        COMMAND ${CMAKE_COMMAND} -E echo
            "analyze: lizard was not found (searched PATH and .venv/Scripts). Install it with 'pip install lizard' and re-run cmake."
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "Standalone analysis suite (unavailable)"
        VERBATIM
    )
endif()

# ============================================================================
# Summary
# ============================================================================

message(STATUS "")
message(STATUS "========================================")
message(STATUS "SAK Utility Configuration Summary")
message(STATUS "========================================")
message(STATUS "Version:           ${PROJECT_VERSION}")
if(CMAKE_CONFIGURATION_TYPES)
    # Multi-config generator: the configuration is chosen at build time by
    # --config, so printing CMAKE_BUILD_TYPE here would name one that is not
    # necessarily the one built.
    message(STATUS "Build Type:        chosen per build (--config): ${CMAKE_CONFIGURATION_TYPES}")
else()
    message(STATUS "Build Type:        ${CMAKE_BUILD_TYPE}")
endif()
message(STATUS "C++ Standard:      C++${CMAKE_CXX_STANDARD}")
message(STATUS "Compiler:          ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "Platform:          ${CMAKE_SYSTEM_NAME}")
message(STATUS "Qt Version:        ${Qt6_VERSION}")
message(STATUS "Build Testing:     ${BUILD_TESTING}")
message(STATUS "Web host glue:     ${SAK_WEB_HOST}")
# Report what is actually instrumented, not what was requested. An option that
# reads ON while nothing carries the instrumentation is the exact failure this
# file already had to fix once for /fsanitize=address.
message(STATUS "ASan:              ${SAK_ASAN_STATE}")
if(LIZARD_EXE)
    message(STATUS "Lizard:            AVAILABLE (cmake --build build --target lizard)")
else()
    message(STATUS "Lizard:            NOT FOUND (the 'analyze' target will fail until installed)")
endif()
if(CPPCHECK)
    message(STATUS "cppcheck:          AVAILABLE")
endif()
if(CLANG_TIDY)
    message(STATUS "clang-tidy:        AVAILABLE")
endif()
message(STATUS "========================================")
if(LIZARD_EXE)
    message(STATUS "Analysis targets:  lizard, analyze")
else()
    message(STATUS "Analysis targets:  analyze (fails: lizard not installed)")
endif()
message(STATUS "========================================")
message(STATUS "")
