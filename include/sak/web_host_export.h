// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_export.h
/// @brief What the two web host DLLs export (docs/WEB_HOST_PLAN.md section 1, R5).
///
/// sak_web_host_policy.dll is linked normally by the program, the glue DLL and the tests: one
/// copy of the runtime's state and of WebHostBridge's meta-object for all of them.
/// sak_web_host.dll is delay-loaded through sak_link_web_host (cmake/SakWebHost.cmake): the
/// program asks webHostAvailability() (web_host_loader.h) before its first view, and exports
/// only functions to a delay-loading module (createWebHostView), never data, which MSVC cannot
/// delay-load (LNK1194). Each DLL's own sources are compiled with its *_BUILDING definition.

#pragma once

#ifdef SAK_WEB_HOST_POLICY_BUILDING
#define SAK_WEB_HOST_POLICY_API __declspec(dllexport)
#else
#define SAK_WEB_HOST_POLICY_API __declspec(dllimport)
#endif

#ifdef SAK_WEB_HOST_BUILDING
#define SAK_WEB_HOST_API __declspec(dllexport)
#else
#define SAK_WEB_HOST_API __declspec(dllimport)
#endif

/// C4251 says a member of an exported class (a QPointer, a std::function, a std::mutex) has no
/// DLL interface of its own. It is pushed off only around the exported QObject classes, whose
/// meta-object must be exported whole: every module that shares their objects is built by one
/// compiler against one C runtime (/MD, checked at configure by sak_link_web_host and on both
/// DLL targets), and those members are private, reached only by the DLL's own member functions.
#define SAK_WEB_HOST_EXPORTED_CLASS_BEGIN __pragma(warning(push)) __pragma(warning(disable : 4251))
#define SAK_WEB_HOST_EXPORTED_CLASS_END   __pragma(warning(pop))
