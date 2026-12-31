# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# The web host's two DLLs and how a program takes them (docs/WEB_HOST_PLAN.md section 1, R5).
#
#   sak_web_host_dll(<target> <building definition>)
#       A first-party DLL of the web host: its exports are compiled with <building definition>
#       (web_host_export.h), and it is written beside the programs of its configuration, where
#       the program manifest pins it by this build's SHA-256 (cmake/web_host_pin.cmake).
#
#   sak_assert_web_host_dll_links(<target>...)
#       Configure fails when a web host DLL reaches sak_foundation through its links: a static
#       copy of app_paths and the logger inside a DLL is a second, empty state (no working
#       directory captured, no log file), and program_integrity in sak_foundation pins the DLLs,
#       so linking it would also be a cycle. The program's folders and log reach the glue through
#       WebHostServices; main() passes whether the run is elevated.
#
#   sak_link_web_host(<target>)
#       How a program, a DLL or a test takes the glue: sak_web_host.dll DELAY-loaded (nothing of
#       QtWebEngine loads until the first view, and a missing file is a plain message, not a
#       start-up failure), the policy DLL linked normally, and the loader compiled into <target>
#       (webHostAvailability catches a failed delay load of THIS module's imports). <target> must
#       be an executable or a shared or module library: /DELAYLOAD is a linker option, and a static
#       library is never linked, so on one it would do nothing (configure fails; a static library
#       takes sak_web_host_delayload instead).
#
#   sak_web_host_delayload (an INTERFACE library, made by sak_add_web_host_delayload())
#       The same as a usage requirement, for a STATIC library whose code makes views (sak_gui):
#       target_link_libraries(<library> PUBLIC sak_web_host_delayload), and every program, DLL
#       and test that links <library> delay-loads the glue and compiles the loader in. PUBLIC,
#       never PRIVATE: a private link of a static library carries only the libraries, not the
#       /DELAYLOAD option, so the glue would become a normal import that loads QtWebEngine at
#       start (configure fails).
#
#   sak_web_host_import_normally(<test program>)
#       A page suite reaches the live QWebEnginePage behind WebHostView, which the glue exports for
#       it, and so imports DATA from the glue (a staticMetaObject for each signal it connects or
#       spies on). A delay load cannot take a data import (LNK1194), so such a test program links
#       sak_web_host.dll NORMALLY and takes no /DELAYLOAD from sak_web_host_delayload, even when a
#       library it links (sak_gui) carries that form. Only a test program (test_*): the application
#       and its DLLs always delay-load the glue. test_web_host_link_data_import proves both halves.
#
#   Both forms: configure fails unless every module that takes the glue, directly or through a
#   library, and both DLLs use the same C runtime, the DLL form (/MD): objects and
#   std::function values cross the DLL boundary. The check runs once over the whole tree, at
#   the end of the top-level configure.

function(sak_web_host_dll target building_definition)
    target_compile_definitions(${target} PRIVATE ${building_definition})
    # Reproducible output (/Brepro, compiler and linker): the same sources link to the same bytes,
    # so the build-hash pin changes only when the DLL does, never because a relink stamped a new
    # time (a test program built earlier in an incremental build then still matches the DLL).
    target_compile_options(${target} PRIVATE /Brepro)
    target_link_options(${target} PRIVATE /Brepro)
    # Beside the programs of each configuration (build/Release, build/Debug, ...), where the
    # program, the tests and the package expect every DLL S.A.K. ships. A generator expression
    # keeps the multi-config generators from adding another configuration folder.
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
    # A single-config generator (Ninja: the clang-cl coverage tree) has no configuration folders of
    # its own, and build/<config> (e934c7bd) put the DLLs where no test looks: that tree's
    # RelWithDebInfo program and tests sit in the build folder itself, and every test importing
    # sak_web_host_policy.dll failed to start (0xc0000135). There each configuration's DLLs go to
    # the folder its tests use, SAK_*_OUTPUT_DIR from the root CMakeLists.txt, the one rule
    # tests/CMakeLists.txt applies. The multi-config layout above is unchanged.
    if(NOT DEFINED SAK_RELWITHDEBINFO_OUTPUT_DIR)
        message(FATAL_ERROR "sak_web_host_dll(${target}): SAK_*_OUTPUT_DIR are not set yet "
                            "(the root CMakeLists.txt sets them before the first web host DLL)")
    endif()
    if(NOT SAK_MULTI_CONFIG)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_DEBUG "${SAK_DEBUG_OUTPUT_DIR}"
            RUNTIME_OUTPUT_DIRECTORY_RELEASE "${SAK_MAIN_OUTPUT_DIR}"
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${SAK_RELWITHDEBINFO_OUTPUT_DIR}")
    endif()
endfunction()

function(_sak_web_host_collect_links target out_var)
    set(seen ${${out_var}})
    get_target_property(direct ${target} LINK_LIBRARIES)
    get_target_property(interface ${target} INTERFACE_LINK_LIBRARIES)
    foreach(dependency IN LISTS direct interface)
        if(dependency MATCHES "^\\$<" OR NOT TARGET ${dependency})
            continue()
        endif()
        get_target_property(aliased ${dependency} ALIASED_TARGET)
        if(aliased)
            set(dependency ${aliased})
        endif()
        get_target_property(imported ${dependency} IMPORTED)
        if(imported OR dependency IN_LIST seen)
            continue()
        endif()
        list(APPEND seen ${dependency})
        _sak_web_host_collect_links(${dependency} seen)
    endforeach()
    set(${out_var} ${seen} PARENT_SCOPE)
endfunction()

function(sak_assert_web_host_dll_links)
    foreach(target IN LISTS ARGN)
        set(reached "")
        _sak_web_host_collect_links(${target} reached)
        if("sak_foundation" IN_LIST reached)
            message(FATAL_ERROR
                "${target} links sak_foundation (through: ${reached}). A web host DLL takes the "
                "program's folders and log through WebHostServices and the elevation from "
                "main(); a static copy inside the DLL would be a second, empty state.")
        endif()
    endforeach()
endfunction()

function(_sak_web_host_runtime_of target out_var)
    get_target_property(runtime ${target} MSVC_RUNTIME_LIBRARY)
    if(NOT runtime)
        set(runtime "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
    set(${out_var} "${runtime}" PARENT_SCOPE)
endfunction()

function(_sak_web_host_assert_runtime target)
    _sak_web_host_runtime_of(${target} target_runtime)
    foreach(dll IN ITEMS sak_web_host sak_web_host_policy)
        _sak_web_host_runtime_of(${dll} dll_runtime)
        if(NOT dll_runtime STREQUAL target_runtime OR NOT dll_runtime MATCHES "DLL")
            message(FATAL_ERROR
                "${target} uses the C runtime '${target_runtime}' and ${dll} '${dll_runtime}'. "
                "Every module that shares the web host's objects uses the same DLL runtime (/MD).")
        endif()
    endforeach()
endfunction()

function(_sak_web_host_directory_targets directory out_var)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(subdirectory IN LISTS subdirectories)
        _sak_web_host_directory_targets("${subdirectory}" nested)
        list(APPEND targets ${nested})
    endforeach()
    set(${out_var} ${targets} PARENT_SCOPE)
endfunction()

# Deferred to the end of the top-level configure (sak_add_web_host_delayload): every target that
# reaches sak_web_host_delayload, through any library, uses the DLLs' runtime, and a static or
# object library that links it directly links it PUBLIC.
function(_sak_web_host_check_delayload_consumers)
    _sak_web_host_directory_targets("${CMAKE_SOURCE_DIR}" targets)
    set(consumers 0)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(NOT type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY|STATIC_LIBRARY|OBJECT_LIBRARY)$")
            continue()
        endif()
        set(reached "")
        _sak_web_host_collect_links(${target} reached)
        if(NOT "sak_web_host_delayload" IN_LIST reached)
            continue()
        endif()
        if(type MATCHES "^(STATIC|OBJECT)_LIBRARY$")
            get_target_property(direct ${target} LINK_LIBRARIES)
            get_target_property(interface ${target} INTERFACE_LINK_LIBRARIES)
            if("sak_web_host_delayload" IN_LIST direct AND
               NOT "sak_web_host_delayload" IN_LIST interface)
                message(FATAL_ERROR
                    "${target} links sak_web_host_delayload PRIVATE. A static library links it "
                    "PUBLIC: a private link carries no /DELAYLOAD to the programs that link "
                    "${target}, and the glue would load QtWebEngine at their start.")
            endif()
        endif()
        _sak_web_host_assert_runtime(${target})
        math(EXPR consumers "${consumers} + 1")
    endforeach()
    message(STATUS "Web host glue delay-loaded by ${consumers} targets (one C runtime, /MD)")
endfunction()

function(sak_add_web_host_delayload)
    if(TARGET sak_web_host_delayload)
        message(FATAL_ERROR "sak_add_web_host_delayload() runs once.")
    endif()
    add_library(sak_web_host_delayload INTERFACE)
    target_link_libraries(sak_web_host_delayload INTERFACE
        sak_web_host_loader sak_web_host_policy sak_web_host delayimp)
    # Evaluated for the program being linked: one that imports the glue normally (a page suite,
    # sak_web_host_import_normally) gets no /DELAYLOAD.
    target_link_options(sak_web_host_delayload INTERFACE
        "$<$<NOT:$<BOOL:$<TARGET_PROPERTY:SAK_WEB_HOST_IMPORTED_NORMALLY>>>:/DELAYLOAD:sak_web_host.dll>")
    # A program that links a library of views (sak_gui) but makes no view imports nothing from the
    # glue, and the linker then says "/DELAYLOAD:sak_web_host.dll ignored; no imports found"
    # (LNK4199) for every such program and test. That is the intended case, not a fault: the option
    # only matters where the glue is imported, so the note is turned off for exactly this number.
    # tests/cmake_probes/web_host_unused_link links one such program with linker warnings as errors.
    target_link_options(sak_web_host_delayload INTERFACE "/IGNORE:4199")
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}"
        CALL _sak_web_host_check_delayload_consumers)
endfunction()

function(sak_web_host_import_normally target)
    get_target_property(type ${target} TYPE)
    if(NOT type STREQUAL "EXECUTABLE" OR NOT target MATCHES "^test_")
        message(FATAL_ERROR
            "sak_web_host_import_normally(${target}): only a test program (test_*) imports the glue "
            "normally; the program and its DLLs delay-load it.")
    endif()
    set_target_properties(${target} PROPERTIES SAK_WEB_HOST_IMPORTED_NORMALLY ON)
    target_link_libraries(${target} PRIVATE sak_web_host)
endfunction()

function(sak_link_web_host target)
    if(NOT TARGET sak_web_host_delayload)
        message(FATAL_ERROR
            "sak_link_web_host(${target}) needs the glue: configure with -DSAK_WEB_HOST=ON.")
    endif()
    get_target_property(type ${target} TYPE)
    if(NOT type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
        message(FATAL_ERROR
            "sak_link_web_host(${target}): ${target} is a ${type}. /DELAYLOAD is a linker option "
            "and only a program or a DLL is linked; a static library takes the glue with "
            "target_link_libraries(${target} PUBLIC sak_web_host_delayload).")
    endif()
    _sak_web_host_assert_runtime(${target})
    target_link_libraries(${target} PRIVATE sak_web_host_delayload)
endfunction()
