// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file registry_snapshot_engine.cpp
/// @brief Registry key snapshot capture for leftover detection

#include "sak/registry_snapshot_engine.h"

#include <array>
#include <optional>

namespace sak {

namespace {
constexpr DWORD kRegistrySubkeyNameBufferChars = 256;
// Breadth budgets. HKCU is writable by the very account being uninstalled from, so a
// planted key can otherwise fan this walk out without bound (memory and CPU) even though
// the depth is capped. Hitting either budget truncates the walk AND records a gap, so an
// elevated caller can never consume the result as complete.
constexpr DWORD kMaxChildKeysPerKey = 8192;
constexpr int kMaxSnapshotKeys = 250'000;
// How many gaps are named; the rest are counted.
constexpr qsizetype kMaxNamedGaps = 10;
}  // namespace

// Monitored registry paths for snapshot
const QStringList RegistrySnapshotEngine::kMonitoredPaths = {
    "HKLM\\SOFTWARE",
    "HKLM\\SOFTWARE\\WOW6432Node",
    R"(HKLM\SYSTEM\CurrentControlSet\Services)",
    "HKCU\\Software",
};

QString RegistrySnapshotGaps::summary() const {
    if (named.isEmpty()) {
        return {};
    }
    if (count <= 1) {
        return named.first();
    }
    return QStringLiteral("%1, and %2 more").arg(named.first()).arg(count - 1);
}

namespace {

// Read every immediate child name of an open key. Why the list may be incomplete goes in
// @p gap: a failed count, a list too wide to walk, an enumeration error, or a key that grew or
// shrank while it was read.
QStringList readChildNames(HKEY key, QString& gap) {
    DWORD count = 0;
    if (RegQueryInfoKeyW(key,
                         nullptr,
                         nullptr,
                         nullptr,
                         &count,
                         nullptr,
                         nullptr,
                         nullptr,
                         nullptr,
                         nullptr,
                         nullptr,
                         nullptr) != ERROR_SUCCESS) {
        gap = QStringLiteral("its subkeys could not be counted");
        return {};
    }
    if (count > kMaxChildKeysPerKey) {
        // Too wide to walk. Truncate and flag instead of growing the result without
        // bound on an attacker-chosen child count.
        gap = QStringLiteral("it has %1 subkeys, more than the %2 read")
                  .arg(count)
                  .arg(kMaxChildKeysPerKey);
        count = kMaxChildKeysPerKey;
    }
    QStringList names;
    std::array<wchar_t, kRegistrySubkeyNameBufferChars> name_buf{};
    for (DWORD i = 0; i < count; ++i) {
        DWORD len = kRegistrySubkeyNameBufferChars;
        const LONG rc =
            RegEnumKeyExW(key, i, name_buf.data(), &len, nullptr, nullptr, nullptr, nullptr);
        if (rc != ERROR_SUCCESS) {
            // ERROR_NO_MORE_ITEMS before the counted end means the child set shrank
            // under us, so this snapshot is not the complete picture either.
            gap = QStringLiteral("its subkeys changed while they were read");
            if (rc == ERROR_NO_MORE_ITEMS) {
                break;
            }
            continue;
        }
        names.append(QString::fromWCharArray(name_buf.data(), len));
    }
    // A child added after the count was sampled would be silently missed. Probe one past
    // the counted end so a key that grew mid-walk is reported, not ignored.
    DWORD probe_len = kRegistrySubkeyNameBufferChars;
    if (RegEnumKeyExW(
            key, count, name_buf.data(), &probe_len, nullptr, nullptr, nullptr, nullptr) ==
            ERROR_SUCCESS &&
        gap.isEmpty()) {
        gap = QStringLiteral("its subkeys changed while they were read");
    }
    return names;
}

/// The live registry, read without following a link.
class LiveRegistryWalkSource final : public RegistryWalkSource {
public:
    [[nodiscard]] RegistryWalkKey read(const QString& hive_name,
                                       const QString& subkey) const override {
        RegistryWalkKey result;
        auto* const hive = hive_name == QLatin1String("HKCU") ? HKEY_CURRENT_USER
                                                              : HKEY_LOCAL_MACHINE;
        HKEY key = nullptr;
        // REG_OPTION_OPEN_LINK opens a registry symbolic link itself instead of silently
        // following it. Without it an attacker-writable REG_LINK could redirect this walk
        // outside the monitored subtree while every emitted path kept a trusted-looking
        // name -- and those names are what an elevated leftover cleanup later deletes.
        const LONG rc = RegOpenKeyExW(
            hive, reinterpret_cast<LPCWSTR>(subkey.utf16()), REG_OPTION_OPEN_LINK, KEY_READ, &key);
        if (rc != ERROR_SUCCESS) {
            result.state = rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND
                               ? RegistryWalkKey::State::Missing
                               : RegistryWalkKey::State::Unreadable;
            result.error = rc;
            return result;
        }
        DWORD link_value_type = 0;
        if (RegQueryValueExW(
                key, L"SymbolicLinkValue", nullptr, &link_value_type, nullptr, nullptr) ==
                ERROR_SUCCESS &&
            link_value_type == REG_LINK) {
            RegCloseKey(key);
            result.state = RegistryWalkKey::State::Link;
            return result;
        }
        result.state = RegistryWalkKey::State::Opened;
        result.children = readChildNames(key, result.child_gap);
        RegCloseKey(key);
        return result;
    }
};

/// The walk's accumulator: the keys captured and what could not be read.
/// Its members point at what it records into, so a const Walk still records.
struct Walk {
    Walk(const RegistryWalkSource& walk_source,
         QSet<QString>& walk_keys,
         RegistrySnapshotGaps& walk_gaps,
         bool& walk_budget_spent)
        : source(&walk_source)
        , keys(&walk_keys)
        , gaps(&walk_gaps)
        , budget_spent(&walk_budget_spent) {}

    const RegistryWalkSource* source;
    QSet<QString>* keys;
    RegistrySnapshotGaps* gaps;
    bool* budget_spent;

    void gap(const QString& what) const {
        if (gaps->named.size() < kMaxNamedGaps) {
            gaps->named.append(what);
        }
        ++gaps->count;
    }

    /// False, once and recorded, when the total key budget is spent.
    [[nodiscard]] bool withinBudget() const {
        if (keys->size() < kMaxSnapshotKeys) {
            return true;
        }
        if (!*budget_spent) {
            *budget_spent = true;
            gap(QStringLiteral("the snapshot stopped at its %1-key limit").arg(kMaxSnapshotKeys));
        }
        return false;
    }
};

QString joinKeyPath(const QString& hiveName, const QString& subkey) {
    return subkey.isEmpty() ? hiveName : hiveName + "\\" + subkey;
}

// HKLM\SOFTWARE\Classes is enormous and irrelevant to leftover detection; skip it.
// Exact name match only: a prefix match also excluded unrelated siblings an attacker (or
// a vendor) can name, such as "ClassesBackup", hiding real leftovers from the diff.
bool shouldSkipChild(const QString& childName, const QString& hiveName, const QString& subkey) {
    return childName.compare(QStringLiteral("Classes"), Qt::CaseInsensitive) == 0 &&
           hiveName == "HKLM" && subkey == "SOFTWARE";
}

QString unreadableReason(LONG error) {
    return error == ERROR_ACCESS_DENIED
               ? QStringLiteral("access denied")
               : QStringLiteral("could not be opened (error %1)").arg(error);
}

/// Read @p subkey and record it: its children when it opened, nothing for a link or a key gone
/// since its parent's listing (neither followed nor recorded, and nothing missed). One that would
/// not open is a named gap, except at the last level (@p lastLevel), where its path is known from
/// its parent's listing and its children are beyond the depth cap anyway: it is recorded and
/// nothing is missed (Windows has keys there no administrator may open).
std::optional<QStringList> readAndRecord(const Walk& walk,
                                         const QString& hiveName,
                                         const QString& subkey,
                                         bool last_level) {
    const QString path = joinKeyPath(hiveName, subkey);
    const RegistryWalkKey key = walk.source->read(hiveName, subkey);
    if (key.state == RegistryWalkKey::State::Unreadable) {
        if (last_level) {
            walk.keys->insert(path);
        } else {
            walk.gap(path + QStringLiteral(": ") + unreadableReason(key.error));
        }
    }
    if (key.state != RegistryWalkKey::State::Opened) {
        return std::nullopt;
    }
    walk.keys->insert(path);
    if (!key.child_gap.isEmpty() && !last_level) {  // a last-level key's children are not walked
        walk.gap(path + QStringLiteral(": ") + key.child_gap);
    }
    return key.children;
}

void walkKey(const Walk& walk,
             const QString& hive_name,
             const QString& subkey,
             int depth,
             bool listed_by_parent) {
    if (depth <= 0 || !walk.withinBudget()) {
        return;
    }
    // Every key is opened, the last level too, so a link is never recorded.
    const std::optional<QStringList> children =
        readAndRecord(walk, hive_name, subkey, depth == 1 && listed_by_parent);
    if (!children) {
        return;
    }
    for (const QString& child : *children) {
        if (shouldSkipChild(child, hive_name, subkey)) {
            continue;
        }
        const QString child_path = subkey.isEmpty() ? child : subkey + "\\" + child;
        walkKey(walk, hive_name, child_path, depth - 1, true);
    }
}

}  // namespace

QSet<QString> RegistrySnapshotEngine::captureSnapshot(bool* reliable, RegistrySnapshotGaps* gaps) {
    const LiveRegistryWalkSource live;
    return captureSnapshotFrom(live, reliable, gaps);
}

QSet<QString> RegistrySnapshotEngine::captureSnapshotFrom(const RegistryWalkSource& source,
                                                          bool* reliable,
                                                          RegistrySnapshotGaps* gaps) {
    QSet<QString> snapshot;
    RegistrySnapshotGaps found;
    bool budget_spent = false;
    const Walk walk(source, snapshot, found, budget_spent);
    for (const auto& path : kMonitoredPaths) {
        const qsizetype separator = path.indexOf('\\');
        walkKey(walk, path.left(separator), path.mid(separator + 1), kDefaultMaxDepth, false);
    }
    if (reliable != nullptr) {
        *reliable = found.count == 0;
    }
    if (gaps != nullptr) {
        *gaps = std::move(found);
    }
    return snapshot;
}

}  // namespace sak
