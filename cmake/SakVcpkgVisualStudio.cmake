# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# vcpkg builds this tree's libraries with the Visual Studio the build compiles with.
#
# vcpkg chooses its own compiler: the newest Visual Studio on the PC, whatever the build uses. With
# Build Tools 2026 installed beside Visual Studio 2022 (the workstation, 2026-11-28) it built zlib,
# bzip2, liblzma and the rest with MSVC 14.52 while the app, generated for "Visual Studio 17 2022",
# compiled with 14.44, and nothing said so: the configure passed and the DLLs linked. vcpkg reads
# the environment variable VCPKG_VISUAL_STUDIO_PATH for the instance to use, and its manifest
# install runs inside project(), so:
#
#   sak_pin_vcpkg_visual_studio()    BEFORE project(). Sets that variable for this configure to the
#       instance the build will compile with, unless the caller's environment already sets it:
#         - a Visual Studio generator: CMAKE_GENERATOR_INSTANCE when the caller or the cache of an
#           earlier configure gives it; on a first configure, the instance the generator is about to
#           take, the newest of the generator's own version with the x64 C++ toolset (vswhere);
#         - any other generator (Ninja): the developer environment the configure runs in
#           (VSINSTALLDIR, as vcvars64 sets it).
#   sak_check_vcpkg_visual_studio()  AFTER project(). Reads the compiler vcpkg says it found
#       (vcpkg-manifest-install.log, "Compiler found:") and fails the configure when it is not in
#       the instance the build's compiler is in. vcpkg's toolchain writes that log again at every
#       install, and vcpkg names its compiler in it each time, also when every package is already
#       installed (it needs the compiler to know that; seen in every such log on the workstation,
#       2026-11-27 to 11-29). A tree configured with VCPKG_MANIFEST_INSTALL=OFF runs no install and
#       keeps the log of its last one, which is what the libraries it still has were built with,
#       so the comparison is the right one there too. A log that names no compiler is said so and
#       not compared.

# The Visual Studio folder above VC/Tools/MSVC in @p tool's path, forward-slashed, or "".
function(sak_visual_studio_of_tool tool out)
    file(TO_CMAKE_PATH "${tool}" _sak_tool)
    if(_sak_tool MATCHES "^(.+)/VC/Tools/MSVC/")
        set(${out} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    else()
        set(${out} "" PARENT_SCOPE)
    endif()
endfunction()

# @p path forward-slashed, with no trailing separator, in lower case: two spellings of one folder
# compare equal.
function(sak_comparable_folder path out)
    file(TO_CMAKE_PATH "${path}" _sak_folder)
    string(REGEX REPLACE "/+$" "" _sak_folder "${_sak_folder}")
    string(TOLOWER "${_sak_folder}" _sak_folder)
    set(${out} "${_sak_folder}" PARENT_SCOPE)
endfunction()

# An optional argument names the vswhere to ask (the test's stand-in).
function(sak_pin_vcpkg_visual_studio)
    if(NOT "$ENV{VCPKG_VISUAL_STUDIO_PATH}" STREQUAL "")
        message(STATUS
            "vcpkg's Visual Studio: $ENV{VCPKG_VISUAL_STUDIO_PATH} (VCPKG_VISUAL_STUDIO_PATH, as the caller set it)")
        return()
    endif()
    set(_sak_instance "")
    set(_sak_reason "")
    if(CMAKE_GENERATOR MATCHES "^Visual Studio ([0-9]+)")
        set(_sak_major "${CMAKE_MATCH_1}")
        if(NOT "${CMAKE_GENERATOR_INSTANCE}" STREQUAL "")
            # "folder" or "folder,version=..." (cmake-generators(7)).
            string(REGEX REPLACE ",.*$" "" _sak_instance "${CMAKE_GENERATOR_INSTANCE}")
            set(_sak_reason "the generator's instance")
        else()
            math(EXPR _sak_next "${_sak_major} + 1")
            set(_sak_x86 "ProgramFiles(x86)")
            set(_sak_vswhere "$ENV{${_sak_x86}}/Microsoft Visual Studio/Installer/vswhere.exe")
            if(ARGC GREATER 0)
                set(_sak_vswhere "${ARGV0}")
            endif()
            if(EXISTS "${_sak_vswhere}")
                execute_process(
                    COMMAND "${_sak_vswhere}" -latest -products * -version "[${_sak_major}.0,${_sak_next}.0)"
                            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64
                            -property installationPath -utf8
                    OUTPUT_VARIABLE _sak_instance
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE _sak_vswhere_result)
                if(NOT _sak_vswhere_result EQUAL 0)
                    set(_sak_instance "")
                endif()
                set(_sak_reason "the newest Visual Studio ${_sak_major} with the x64 C++ toolset, which the generator takes")
            endif()
        endif()
    elseif(NOT "$ENV{VSINSTALLDIR}" STREQUAL "")
        set(_sak_instance "$ENV{VSINSTALLDIR}")
        set(_sak_reason "the developer environment this configure runs in")
    endif()
    if("${_sak_instance}" STREQUAL "")
        # Nothing names the build's instance yet; sak_check_vcpkg_visual_studio still compares.
        message(STATUS "vcpkg's Visual Studio: left to vcpkg (no instance is known before project())")
        return()
    endif()
    file(TO_NATIVE_PATH "${_sak_instance}" _sak_native)
    string(REGEX REPLACE "[\\\\/]+$" "" _sak_native "${_sak_native}")
    set(ENV{VCPKG_VISUAL_STUDIO_PATH} "${_sak_native}")
    message(STATUS "vcpkg's Visual Studio: ${_sak_native} (${_sak_reason})")
endfunction()

function(sak_check_vcpkg_visual_studio)
    set(_sak_log "${CMAKE_BINARY_DIR}/vcpkg-manifest-install.log")
    if(NOT EXISTS "${_sak_log}")
        return()  # no vcpkg manifest install in this tree
    endif()
    # The instance the build compiles with: the compiler's own, or for a compiler from outside
    # Visual Studio (clang-cl) the developer environment whose headers and libraries it uses.
    sak_visual_studio_of_tool("${CMAKE_CXX_COMPILER}" _sak_build)
    if("${_sak_build}" STREQUAL "" AND NOT "$ENV{VSINSTALLDIR}" STREQUAL "")
        set(_sak_build "$ENV{VSINSTALLDIR}")
    endif()
    if("${_sak_build}" STREQUAL "")
        return()  # this build names no Visual Studio to compare with
    endif()
    file(STRINGS "${_sak_log}" _sak_found REGEX "^Compiler found: ")
    if(NOT _sak_found)
        message(STATUS "vcpkg's compiler: not named in ${_sak_log}, so not compared with the build's")
        return()
    endif()
    sak_comparable_folder("${_sak_build}" _sak_build_key)
    # One line for each triplet vcpkg installed for; every one must be the build's instance.
    foreach(_sak_line IN LISTS _sak_found)
        string(REGEX REPLACE "^Compiler found: *" "" _sak_vcpkg_compiler "${_sak_line}")
        sak_visual_studio_of_tool("${_sak_vcpkg_compiler}" _sak_vcpkg)
        sak_comparable_folder("${_sak_vcpkg}" _sak_vcpkg_key)
        if(NOT _sak_build_key STREQUAL _sak_vcpkg_key)
            message(FATAL_ERROR
                "vcpkg built this tree's libraries with ${_sak_vcpkg_compiler}, and the build compiles "
                "with the Visual Studio at ${_sak_build}: two toolsets in one program. Configure again "
                "(the build's instance is known now, and vcpkg is given it). If the environment sets "
                "VCPKG_VISUAL_STUDIO_PATH, it names another instance: unset it. A tree configured with "
                "-DVCPKG_MANIFEST_INSTALL=OFF keeps the libraries of its last install: configure it once "
                "with the install on.")
        endif()
    endforeach()
    message(STATUS "vcpkg's compiler: ${_sak_vcpkg_compiler} (the build's Visual Studio)")
endfunction()
