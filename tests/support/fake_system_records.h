// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file fake_system_records.h
/// @brief An in-memory SystemRecords for the Advanced Uninstall record-scanner suites.
///
/// Holds a registry (keys with values, per root and view) and a file system (files with bytes,
/// folders) in maps, so a suite states exactly what Windows "has" and the scanners read only that.
/// A key or path added to failedKeys/failedPaths reads as Failed, to drive the fail-closed paths.

#include "sak/system_records.h"

#include <QHash>
#include <QMap>
#include <QSet>

namespace sak::test {

class FakeSystemRecords final : public SystemRecords {
public:
    FakeSystemRecords() = default;
    ~FakeSystemRecords() override = default;
    FakeSystemRecords(const FakeSystemRecords&) = delete;
    FakeSystemRecords& operator=(const FakeSystemRecords&) = delete;
    FakeSystemRecords(FakeSystemRecords&&) = delete;
    FakeSystemRecords& operator=(FakeSystemRecords&&) = delete;

    /// Make key @p path (and every key above it) exist.
    void addKey(RegistryRoot root, const QString& path, RegistryView view = RegistryView::Native) {
        QString walk;
        for (const QString& part : path.split(QLatin1Char('\\'), Qt::SkipEmptyParts)) {
            walk = walk.isEmpty() ? part : walk + QLatin1Char('\\') + part;
            const QString id = keyId(root, walk, view);
            m_keys[id];
            m_keyNames.insert(id, part);  // subkeys() answers with the name as written
        }
    }
    void addValue(RegistryRoot root,
                  const QString& path,
                  const RegistryValue& value,
                  RegistryView view = RegistryView::Native) {
        addKey(root, path, view);
        auto& values = m_keys[keyId(root, path, view)];
        for (RegistryValue& existing : values) {
            if (existing.name.compare(value.name, Qt::CaseInsensitive) == 0) {
                existing = value;
                return;
            }
        }
        values.append(value);
    }
    void addText(RegistryRoot root,
                 const QString& path,
                 const QString& name,
                 const QString& text,
                 RegistryView view = RegistryView::Native) {
        addValue(root, path, RegistryValue::fromText(name, text), view);
    }
    void addDword(RegistryRoot root,
                  const QString& path,
                  const QString& name,
                  std::uint32_t number,
                  RegistryView view = RegistryView::Native) {
        addValue(root, path, RegistryValue::fromDword(name, number), view);
    }
    void failKey(RegistryRoot root, const QString& path, RegistryView view = RegistryView::Native) {
        m_failedKeys.insert(keyId(root, path, view));
    }
    void removeKeyTree(RegistryRoot root,
                       const QString& path,
                       RegistryView view = RegistryView::Native) {
        const QString id = keyId(root, path, view);
        for (auto it = m_keys.begin(); it != m_keys.end();) {
            if (it.key() == id || it.key().startsWith(id + QLatin1Char('\\'))) {
                it = m_keys.erase(it);
            } else {
                ++it;
            }
        }
    }
    [[nodiscard]] bool hasKey(RegistryRoot root,
                              const QString& path,
                              RegistryView view = RegistryView::Native) const {
        return m_keys.contains(keyId(root, path, view));
    }

    void addFile(const QString& path, const QByteArray& bytes = QByteArray("x")) {
        const QString id = comparableRecordPath(path);
        m_files.insert(id, bytes);
        addFolder(id.left(id.lastIndexOf(QLatin1Char('\\'))));
        m_names.insert(id, path.mid(path.lastIndexOf(QLatin1Char('\\')) + 1));
    }
    void addFolder(const QString& path) {
        QString id = comparableRecordPath(path);
        while (id.contains(QLatin1Char('\\'))) {
            m_folders.insert(id);
            id = id.left(id.lastIndexOf(QLatin1Char('\\')));
        }
        m_folders.insert(id);
    }
    void removeFile(const QString& path) { m_files.remove(comparableRecordPath(path)); }
    void failPath(const QString& path) { m_failedPaths.insert(comparableRecordPath(path)); }
    void setWindowsDirectory(const QString& path) { m_windows = path; }
    /// Mark @p path as one an ordinary account can change (onlyAdministratorsCanChange false).
    void markUserWritable(const QString& path) {
        m_userWritable.insert(comparableRecordPath(path));
    }
    void setCurrentUserSid(const QString& sid) { m_currentSid = sid; }

    [[nodiscard]] int writes() const { return m_writes; }

    // -- SystemRecords --

    [[nodiscard]] RecordRead<QStringList> subkeys(RegistryRoot root,
                                                  const QString& path,
                                                  RegistryView view) const override {
        const QString id = keyId(root, path, view);
        if (m_failedKeys.contains(id)) {
            return {ReadStatus::Failed, {}};
        }
        // A root itself (an empty path, as HKEY_USERS is listed) always exists.
        const bool is_root = path.split(QLatin1Char('\\'), Qt::SkipEmptyParts).isEmpty();
        if (!is_root && !m_keys.contains(id)) {
            return {ReadStatus::NotFound, {}};
        }
        QStringList names;
        const QString prefix = is_root ? id : id + QLatin1Char('\\');
        for (auto it = m_keys.constBegin(); it != m_keys.constEnd(); ++it) {
            if (it.key().startsWith(prefix) && !it.key().mid(prefix.size()).contains('\\')) {
                names.append(m_keyNames.value(it.key(), it.key().mid(prefix.size())));
            }
        }
        return {ReadStatus::Ok, names};
    }
    [[nodiscard]] RecordRead<QVector<RegistryValue>> values(RegistryRoot root,
                                                            const QString& path,
                                                            RegistryView view) const override {
        const QString id = keyId(root, path, view);
        if (m_failedKeys.contains(id)) {
            return {ReadStatus::Failed, {}};
        }
        if (!m_keys.contains(id)) {
            return {ReadStatus::NotFound, {}};
        }
        return {ReadStatus::Ok, m_keys.value(id)};
    }
    [[nodiscard]] RecordRead<RegistryValue> value(RegistryRoot root,
                                                  const QString& path,
                                                  RegistryView view,
                                                  const QString& name) const override {
        const auto all = values(root, path, view);
        if (!all.ok()) {
            return {all.status, {}};
        }
        for (const RegistryValue& entry : all.value) {
            if (entry.name.compare(name, Qt::CaseInsensitive) == 0) {
                return {ReadStatus::Ok, entry};
            }
        }
        return {ReadStatus::NotFound, {}};
    }
    [[nodiscard]] bool isFile(const QString& path) const override {
        return m_files.contains(comparableRecordPath(path));
    }
    [[nodiscard]] bool isDirectory(const QString& path) const override {
        return m_folders.contains(comparableRecordPath(path));
    }
    [[nodiscard]] RecordRead<QStringList> listDirectory(const QString& path) const override {
        const QString id = comparableRecordPath(path);
        if (m_failedPaths.contains(id)) {
            return {ReadStatus::Failed, {}};
        }
        if (!m_folders.contains(id)) {
            return {ReadStatus::NotFound, {}};
        }
        QStringList names;
        const QString prefix = id + QLatin1Char('\\');
        for (auto it = m_files.constBegin(); it != m_files.constEnd(); ++it) {
            if (it.key().startsWith(prefix) && !it.key().mid(prefix.size()).contains('\\')) {
                names.append(m_names.value(it.key()));
            }
        }
        for (const QString& folder : m_folders) {
            if (folder.startsWith(prefix) && !folder.mid(prefix.size()).contains('\\')) {
                names.append(folder.mid(prefix.size()));
            }
        }
        return {ReadStatus::Ok, names};
    }
    [[nodiscard]] RecordRead<QByteArray> readFile(const QString& path,
                                                  qint64 maxBytes) const override {
        const QString id = comparableRecordPath(path);
        if (m_failedPaths.contains(id)) {
            return {ReadStatus::Failed, {}};
        }
        if (!m_files.contains(id)) {
            return {ReadStatus::NotFound, {}};
        }
        const QByteArray bytes = m_files.value(id);
        if (bytes.size() > maxBytes) {
            return {ReadStatus::Failed, {}};
        }
        return {ReadStatus::Ok, bytes};
    }
    [[nodiscard]] QString windowsDirectory() const override { return m_windows; }
    [[nodiscard]] bool onlyAdministratorsCanChange(const QString& path) const override {
        return !m_userWritable.contains(comparableRecordPath(path));
    }
    [[nodiscard]] QString currentUserSid() const override { return m_currentSid; }
    [[nodiscard]] bool createKey(RegistryRoot root,
                                 const QString& path,
                                 RegistryView view) override {
        ++m_writes;
        addKey(root, path, view);
        return true;
    }
    [[nodiscard]] bool setValue(RegistryRoot root,
                                const QString& path,
                                RegistryView view,
                                const RegistryValue& value) override {
        ++m_writes;
        if (!m_keys.contains(keyId(root, path, view))) {
            return false;
        }
        addValue(root, path, value, view);
        return true;
    }

private:
    [[nodiscard]] static QString keyId(RegistryRoot root, const QString& path, RegistryView view) {
        const QString parts =
            path.split(QLatin1Char('\\'), Qt::SkipEmptyParts).join(QLatin1Char('\\'));
        return QStringLiteral("%1|%2|%3")
            .arg(static_cast<int>(root))
            .arg(static_cast<int>(view))
            .arg(parts.toLower());
    }

    QMap<QString, QVector<RegistryValue>> m_keys;
    QHash<QString, QString> m_keyNames;
    QSet<QString> m_failedKeys;
    QMap<QString, QByteArray> m_files;
    QHash<QString, QString> m_names;
    QSet<QString> m_folders;
    QSet<QString> m_failedPaths;
    QString m_windows = QStringLiteral("C:\\Windows");
    QSet<QString> m_userWritable;
    QString m_currentSid = QStringLiteral("S-1-5-21-1-2-3-1001");
    int m_writes = 0;
};

}  // namespace sak::test
