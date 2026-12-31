// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file shell_open_record.h
/// @brief What the shell-open helpers (openWebUrlInShell, openMailtoInShell) would have handed
///        the shell, the address and the working directory, through the process fault injector:
///        no test opens a browser or a mail program.

#pragma once

#include "sak/process_runner.h"

#include <QList>
#include <QStringList>

#include <optional>

namespace sak::test_support {

struct ShellOpenRecord {
    QStringList addresses;
    QList<QStringList> directories;
};

/// An injector that records each open in @p record and answers that the shell took it.
inline sak::ProcessFaultInjector recordShellOpens(ShellOpenRecord& record) {
    return [&record](const QString& address,
                     const QStringList& args) -> std::optional<sak::ProcessResult> {
        record.addresses << address;
        record.directories << args;
        sak::ProcessResult accepted;
        accepted.exit_code = 0;
        return accepted;
    };
}

}  // namespace sak::test_support
