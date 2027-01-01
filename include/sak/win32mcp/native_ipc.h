// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QtGlobal>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace sak::win32mcp {

using NativeIpcHandle = HANDLE;
inline const NativeIpcHandle kInvalidNativeIpcHandle = INVALID_HANDLE_VALUE;

inline void closeNativeIpcHandle(NativeIpcHandle handle) {
    if (handle != kInvalidNativeIpcHandle) {
        CloseHandle(handle);
    }
}

[[nodiscard]] inline bool nativeIpcHandleIsValid(NativeIpcHandle handle) {
    return handle != kInvalidNativeIpcHandle;
}

/// This process's own id, as the rendezvous record spells it. The record stores
/// a qint64 and both platforms have to widen into it, so the widening lives
/// here once instead of at every site that writes or compares the field.
[[nodiscard]] inline qint64 currentProcessId() {
    return static_cast<qint64>(GetCurrentProcessId());
}

}  // namespace sak::win32mcp
