// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_legacy_migration.h
/// @brief What converting the technician's own workflows from the old format did: the first time
/// the Workflows library opens (FlowLibrary::convertLegacyWorkflows), each file the old engine
/// kept in data/ai/workflows is read (FlowLegacyReader), converted (FlowLegacyConverter), checked
/// (FlowLint) and saved into the technician's workflow store with a change note saying it was
/// converted.
///
/// Nothing is ever dropped. A file that cannot be read, converted, checked or saved stays where
/// it is and is listed, with the reason, in data/flows/conversion-report.json; only a file whose
/// workflow was saved is moved, into data/flows/legacy/. Running it again converts nothing twice:
/// a converted file is no longer in the old folder, and one whose workflow an earlier run saved
/// (but could not move) is moved without a second save. The old built-ins are not converted again:
/// the Workflows tab's own built-ins replace them, so a file with a built-in's id is listed and
/// kept. Everything written is inside S.A.K.'s data folder, and no link is followed.

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace sak::flow {

/// One old workflow saved into the store.
struct FlowLegacyConverted {
    QString legacy_id;  ///< the old file's id
    QString title;
    QString flow_id;    ///< the id it was saved as
    QString file;       ///< the old file's name
    /// Where the old file went ("legacy/<name>"), or empty when it could not be moved.
    QString moved_to;
    /// Why the old file is still in the old folder, or anything else worth saying; may be empty.
    QString note;
};

/// One old workflow that was not converted: its file stays where it is.
struct FlowLegacyNotConverted {
    QString legacy_id;  ///< empty when the file could not be read as an old workflow
    QString title;
    QString reason;
    QString file;
};

struct FlowLegacyMigration {
    /// The report's name in the store's folder (data/flows).
    static constexpr const char* kReportName = "conversion-report.json";
    /// The folder in the store's folder that converted files are moved into.
    static constexpr const char* kLegacyFolder = "legacy";
    /// Who the store's journal says made a converted workflow.
    static constexpr const char* kChangedBy = "conversion";
    /// Most old files read, and the largest; the old engine read no more.
    static constexpr int kMaxFiles = 512;
    static constexpr qint64 kMaxFileBytes = qint64{1024} * 1024;
    /// Numbered tries for a free name in legacy/ ("-2" to "-99").
    static constexpr int kMaxNameTries = 99;

    QVector<FlowLegacyConverted> converted;
    QVector<FlowLegacyNotConverted> not_converted;
    /// Why the old folder could not be looked at, or its workflows not saved at all (nothing was
    /// changed); empty otherwise.
    QString error;
    /// Where conversion-report.json was written, and why it could not be, when it could not.
    QString report_path;
    QString report_error;

    /// The content of conversion-report.json: when, from where, and every file's outcome.
    [[nodiscard]] QJsonObject report(const QString& when, const QString& from) const;
    /// One line per outcome for the log; empty when the old folder held nothing.
    [[nodiscard]] QStringList notes() const;
};

}  // namespace sak::flow
