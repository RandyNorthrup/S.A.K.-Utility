// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file uninstall_change_journal.cpp
/// @brief What a leftover cleanup changed, recorded before each change, and its undo.

#include "sak/uninstall_change_journal.h"

#include "sak/app_paths.h"
#include "sak/process_runner.h"
#include "sak/user_accounts.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>

#include <windows.h>

namespace sak {

namespace {

constexpr int kMaxExportKeys = 50'000;
constexpr qint64 kMaxExportBytes = 64LL * 1024 * 1024;
constexpr qint64 kMaxJournalBytes = 512LL * 1024 * 1024;
constexpr qint64 kMaxTaskXmlBytes = 4LL * 1024 * 1024;
constexpr int kTaskRegisterTimeoutMs = 30'000;
QString kJournalName() {
    return QStringLiteral("journal.json");
}
QString kServicesKey() {
    return QStringLiteral("SYSTEM\\CurrentControlSet\\Services");
}
QString kFirewallRules() {
    return QStringLiteral(
        "SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\"
        "FirewallPolicy\\FirewallRules");
}

// Journal field names.
QString kKind() {
    return QStringLiteral("kind");
}
QString kTarget() {
    return QStringLiteral("target");
}
QString kValue() {
    return QStringLiteral("value");
}
QString kState() {
    return QStringLiteral("state");
}
QString kRecordedAt() {
    return QStringLiteral("recorded_at");
}
QString kRegistry() {
    return QStringLiteral("registry");
}
QString kService() {
    return QStringLiteral("service");
}
QString kTask() {
    return QStringLiteral("task");
}
QString kFirewall() {
    return QStringLiteral("firewall");
}
QString kStatePending() {
    return QStringLiteral("pending");
}
QString kStateDone() {
    return QStringLiteral("done");
}
QString kStateFailed() {
    return QStringLiteral("failed");
}

QString kindName(LeftoverItem::Type type) {
    switch (type) {
    case LeftoverItem::Type::File:
        return QStringLiteral("file");
    case LeftoverItem::Type::Folder:
        return QStringLiteral("folder");
    case LeftoverItem::Type::RegistryKey:
    case LeftoverItem::Type::ShellExtension:
        return QStringLiteral("registry_key");
    case LeftoverItem::Type::RegistryValue:
        return QStringLiteral("registry_value");
    case LeftoverItem::Type::Service:
        return QStringLiteral("service");
    case LeftoverItem::Type::ScheduledTask:
        return QStringLiteral("scheduled_task");
    case LeftoverItem::Type::FirewallRule:
        return QStringLiteral("firewall_rule");
    case LeftoverItem::Type::StartupEntry:
        return QStringLiteral("startup_entry");
    }
    return QStringLiteral("unknown");
}

QJsonObject valueToJson(const RegistryValue& value) {
    return {
        {QStringLiteral("name"), value.name},
        {QStringLiteral("type"), static_cast<qint64>(value.type)},
        {QStringLiteral("data"), QString::fromLatin1(value.raw.toBase64())},
    };
}

RegistryValue valueFromJson(const QJsonObject& object) {
    RegistryValue value;
    value.name = object.value(QStringLiteral("name")).toString();
    value.type = static_cast<std::uint32_t>(object.value(QStringLiteral("type")).toInteger());
    value.raw = QByteArray::fromBase64(object.value(QStringLiteral("data")).toString().toLatin1());
    return value;
}

/// Write back each of @p values that @p path does not have. One that is there now (or that
/// cannot be read) is someone's since the cleanup and is left as it is, so a second undo
/// changes nothing. Counts what it wrote in @p written; empty on success, otherwise why not.
QString restoreMissingValues(SystemRecords& records,
                             const RegistryLocation& location,
                             const QString& path,
                             const QJsonArray& values,
                             int& written) {
    for (const QJsonValue entry : values) {
        const RegistryValue value = valueFromJson(entry.toObject());
        if (records.value(location.root, path, RegistryView::Native, value.name).status !=
            ReadStatus::NotFound) {
            continue;
        }
        if (!records.setValue(location.root, path, RegistryView::Native, value)) {
            return QStringLiteral("a value of %1 could not be written").arg(path);
        }
        ++written;
    }
    return {};
}

struct ExportState {
    const SystemRecords* records;
    RegistryRoot root = RegistryRoot::LocalMachine;
    QJsonArray keys;
    qint64 bytes = 0;
};

/// Export the key at @p path (below the root) and everything under it. Empty on success.
QString exportKey(ExportState& state, const QString& path, const QString& relative) {
    if (state.keys.size() >= kMaxExportKeys) {
        return QStringLiteral("the key holds more than %1 keys").arg(kMaxExportKeys);
    }
    const auto values = state.records->values(state.root, path, RegistryView::Native);
    const auto subkeys = state.records->subkeys(state.root, path, RegistryView::Native);
    if (!values.ok() || !subkeys.ok()) {
        return QStringLiteral("%1 could not be read").arg(path);
    }
    QJsonArray value_list;
    for (const RegistryValue& value : values.value) {
        state.bytes += value.raw.size();
        value_list.append(valueToJson(value));
    }
    if (state.bytes > kMaxExportBytes) {
        return QStringLiteral("the key holds more than %1 bytes of values").arg(kMaxExportBytes);
    }
    state.keys.append(
        QJsonObject{{QStringLiteral("path"), relative}, {QStringLiteral("values"), value_list}});
    for (const QString& name : subkeys.value) {
        const QString child_relative = relative.isEmpty() ? name
                                                          : relative + QLatin1Char('\\') + name;
        if (QString failed = exportKey(state, path + QLatin1Char('\\') + name, child_relative);
            !failed.isEmpty()) {
            return failed;
        }
    }
    return {};
}

// -- Services ----------------------------------------------------------------------------------

void applyServiceField(const RegistryValue& value, ServiceDefinition& service) {
    const QString field = value.name.toLower();
    if (field == QLatin1String("imagepath")) {
        service.image_path = value.text();
    } else if (field == QLatin1String("displayname")) {
        service.display_name = value.text();
    } else if (field == QLatin1String("objectname")) {
        service.account = value.text();
    } else if (field == QLatin1String("type")) {
        service.type = value.dword().value_or(0);
    } else if (field == QLatin1String("start")) {
        service.start = value.dword().value_or(0);
    } else if (field == QLatin1String("errorcontrol")) {
        service.error_control = value.dword().value_or(0);
    }
}

std::expected<ServiceDefinition, QString> readServiceDefinition(const SystemRecords& records,
                                                                const QString& name) {
    const auto values = records.values(RegistryRoot::LocalMachine,
                                       kServicesKey() + QLatin1Char('\\') + name,
                                       RegistryView::Native);
    if (!values.ok()) {
        return std::unexpected(QStringLiteral("the service's definition could not be read"));
    }
    ServiceDefinition service;
    service.name = name;
    for (const RegistryValue& value : values.value) {
        applyServiceField(value, service);
    }
    if (service.image_path.isEmpty() || service.type == 0) {
        return std::unexpected(QStringLiteral("the service's definition names no program"));
    }
    return service;
}

QJsonObject serviceToJson(const ServiceDefinition& service) {
    return {
        {QStringLiteral("name"), service.name},
        {QStringLiteral("display_name"), service.display_name},
        {QStringLiteral("image_path"), service.image_path},
        {QStringLiteral("type"), static_cast<qint64>(service.type)},
        {QStringLiteral("start"), static_cast<qint64>(service.start)},
        {QStringLiteral("error_control"), static_cast<qint64>(service.error_control)},
        {QStringLiteral("account"), service.account},
    };
}

ServiceDefinition serviceFromJson(const QJsonObject& object) {
    ServiceDefinition service;
    service.name = object.value(QStringLiteral("name")).toString();
    service.display_name = object.value(QStringLiteral("display_name")).toString();
    service.image_path = object.value(QStringLiteral("image_path")).toString();
    service.type = static_cast<std::uint32_t>(object.value(QStringLiteral("type")).toInteger());
    service.start = static_cast<std::uint32_t>(object.value(QStringLiteral("start")).toInteger());
    service.error_control =
        static_cast<std::uint32_t>(object.value(QStringLiteral("error_control")).toInteger());
    service.account = object.value(QStringLiteral("account")).toString();
    return service;
}

// -- Tasks and firewall rules ------------------------------------------------------------------

/// The task's XML file under %windir%\System32\Tasks for task path @p name ("\Acme\Updater").
QString taskFile(const SystemRecords& records, const QString& name) {
    QString relative = name.trimmed();
    relative.replace(QLatin1Char('/'), QLatin1Char('\\'));
    while (relative.startsWith(QLatin1Char('\\'))) {
        relative.remove(0, 1);
    }
    const QStringList parts = relative.split(QLatin1Char('\\'));
    if (relative.isEmpty() || parts.contains(QStringLiteral("..")) ||
        parts.contains(QStringLiteral("."))) {
        return {};
    }
    return records.windowsDirectory() + QStringLiteral("\\System32\\Tasks\\") + relative;
}

/// A rule definition's field ("Name", "Dir", "App") from "v2.30|Action=Allow|Dir=In|...".
QString ruleField(const QString& definition, const QString& field) {
    for (const QString& part : definition.split(QLatin1Char('|'))) {
        if (part.startsWith(field + QLatin1Char('='), Qt::CaseInsensitive)) {
            return part.mid(field.size() + 1);
        }
    }
    return {};
}

/// Whether rule @p definition is one the netsh delete for @p item removes: the same name, and the
/// same direction and program when the item carries them.
bool ruleMatchesItem(const QString& definition, const LeftoverItem& item) {
    if (ruleField(definition, QStringLiteral("Name"))
            .compare(item.path.trimmed(), Qt::CaseInsensitive) != 0) {
        return false;
    }
    const QString direction = item.firewallDirection.trimmed();
    if (!direction.isEmpty() &&
        ruleField(definition, QStringLiteral("Dir")).compare(direction, Qt::CaseInsensitive) != 0) {
        return false;
    }
    const QString program = item.firewallProgram.trimmed();
    return program.isEmpty() ||
           comparableRecordPath(ruleField(definition, QStringLiteral("App"))) ==
               comparableRecordPath(program);
}

std::expected<QJsonArray, QString> backupFirewallRules(const SystemRecords& records,
                                                       const LeftoverItem& item) {
    const auto values =
        records.values(RegistryRoot::LocalMachine, kFirewallRules(), RegistryView::Native);
    if (!values.ok()) {
        return std::unexpected(QStringLiteral("the firewall's rules could not be read"));
    }
    QJsonArray rules;
    for (const RegistryValue& value : values.value) {
        if (ruleMatchesItem(value.text(), item)) {
            rules.append(valueToJson(value));
        }
    }
    if (rules.isEmpty()) {
        return std::unexpected(
            QStringLiteral("no firewall rule definition by that name was found to record"));
    }
    return rules;
}

// -- What is recorded for each kind ---------------------------------------------------------------

std::expected<QJsonObject, QString> recordRegistry(const SystemRecords& records,
                                                   const LeftoverItem& item) {
    QJsonObject entry;
    const bool value_item = item.type == LeftoverItem::Type::RegistryValue ||
                            (item.type == LeftoverItem::Type::StartupEntry &&
                             !item.registryValueName.isEmpty());
    if (!value_item) {
        auto tree = UninstallChangeJournal::exportRegistryTree(records, item.path);
        if (!tree) {
            return std::unexpected(tree.error());
        }
        entry.insert(kRegistry(), *tree);
        return entry;
    }
    const std::optional<RegistryLocation> location = parseRegistryLocation(item.path);
    if (!location) {
        return std::unexpected(QStringLiteral("the key path names no registry root"));
    }
    const auto value =
        records.value(location->root, location->path, RegistryView::Native, item.registryValueName);
    if (!value.ok()) {
        return std::unexpected(QStringLiteral("the value could not be read"));
    }
    entry.insert(kRegistry(),
                 QJsonObject{
                     {QStringLiteral("root"), registryRootName(location->root)},
                     {QStringLiteral("path"), location->path},
                     {
                         QStringLiteral("keys"),
                         QJsonArray{
                             QJsonObject{
                                 {QStringLiteral("path"), QString()},
                                 {
                                     QStringLiteral("values"),
                                     QJsonArray{valueToJson(value.value)},
                                 },
                             },
                         },
                     },
                 });
    return entry;
}

std::expected<QJsonObject, QString> recordService(const SystemRecords& records,
                                                  const LeftoverItem& item) {
    const QString name = item.path.trimmed();
    auto definition = readServiceDefinition(records, name);
    if (!definition) {
        return std::unexpected(definition.error());
    }
    auto tree = UninstallChangeJournal::exportRegistryTree(
        records, QStringLiteral("HKLM\\") + kServicesKey() + QLatin1Char('\\') + name);
    if (!tree) {
        return std::unexpected(tree.error());
    }
    return QJsonObject{{kService(), serviceToJson(*definition)}, {kRegistry(), *tree}};
}

std::expected<QJsonObject, QString> recordTask(const SystemRecords& records,
                                               const LeftoverItem& item) {
    const QString file = taskFile(records, item.path);
    const auto xml = file.isEmpty() ? RecordRead<QByteArray>{}
                                    : records.readFile(file, kMaxTaskXmlBytes);
    if (!xml.ok() || xml.value.isEmpty()) {
        return std::unexpected(QStringLiteral("the task's definition could not be read"));
    }
    return QJsonObject{
        {
            kTask(),
            QJsonObject{
                {QStringLiteral("path"), item.path.trimmed()},
                {QStringLiteral("xml"), QString::fromLatin1(xml.value.toBase64())},
            },
        },
    };
}

std::expected<QJsonObject, QString> recordFirewall(const SystemRecords& records,
                                                   const LeftoverItem& item) {
    auto rules = backupFirewallRules(records, item);
    if (!rules) {
        return std::unexpected(rules.error());
    }
    return QJsonObject{{kFirewall(), *rules}};
}

/// Whether deleting @p item changes the registry (a key, a value, or a Run-value startup entry).
bool changesRegistry(const LeftoverItem& item) {
    using Type = LeftoverItem::Type;
    return item.type == Type::RegistryKey || item.type == Type::ShellExtension ||
           item.type == Type::RegistryValue ||
           (item.type == Type::StartupEntry && !item.registryValueName.isEmpty());
}

std::expected<QJsonObject, QString> recordForItem(const SystemRecords& records,
                                                  const LeftoverItem& item) {
    if (changesRegistry(item)) {
        return recordRegistry(records, item);
    }
    if (item.type == LeftoverItem::Type::Service) {
        return recordService(records, item);
    }
    if (item.type == LeftoverItem::Type::ScheduledTask) {
        return recordTask(records, item);
    }
    if (item.type == LeftoverItem::Type::FirewallRule) {
        return recordFirewall(records, item);
    }
    // A file, folder or shortcut: what it was. The Recycle Bin, when used, is its undo.
    return QJsonObject{{QStringLiteral("size"), item.sizeBytes}};
}

// -- Undo ---------------------------------------------------------------------------------------

/// A built-in account CreateService can use with no password.
bool isBuiltInServiceAccount(const QString& account) {
    static const QStringList kAccounts = {
        QString(),
        QStringLiteral("localsystem"),
        QStringLiteral("nt authority\\localservice"),
        QStringLiteral("nt authority\\networkservice"),
        QStringLiteral("nt authority\\local service"),
        QStringLiteral("nt authority\\network service"),
    };
    return kAccounts.contains(account.trimmed().toLower());
}

JournalUndoStep undoService(const QJsonObject& entry,
                            SystemRecords& records,
                            SystemChanges& changes) {
    const ServiceDefinition service = serviceFromJson(entry.value(kService()).toObject());
    JournalUndoStep step{.target = service.name, .ok = false, .message = {}};
    if (!changes.serviceExists(service.name)) {
        if (!isBuiltInServiceAccount(service.account)) {
            step.message =
                QStringLiteral("it ran as %1, whose password is needed to create it again")
                    .arg(service.account);
            return step;
        }
        if (QString failed = changes.createService(service); !failed.isEmpty()) {
            step.message = std::move(failed);
            return step;
        }
    }
    step.message = UninstallChangeJournal::restoreRegistryTree(records,
                                                               entry.value(kRegistry()).toObject());
    step.ok = step.message.isEmpty();
    if (step.ok) {
        step.message = QStringLiteral("service registered again");
    }
    return step;
}

JournalUndoStep undoTask(const QJsonObject& entry,
                         const SystemRecords& records,
                         SystemChanges& changes) {
    const QJsonObject task = entry.value(kTask()).toObject();
    const QString path = task.value(QStringLiteral("path")).toString();
    JournalUndoStep step{.target = path, .ok = false, .message = {}};
    const QString file = taskFile(records, path);
    if (!file.isEmpty() && records.isFile(file)) {
        step.ok = true;
        step.message = QStringLiteral("already registered");
        return step;
    }
    const QByteArray xml =
        QByteArray::fromBase64(task.value(QStringLiteral("xml")).toString().toLatin1());
    step.message = changes.registerTask(path, xml);
    step.ok = step.message.isEmpty();
    if (step.ok) {
        step.message = QStringLiteral("task registered again");
    }
    return step;
}

JournalUndoStep undoFirewall(const QJsonObject& entry, SystemRecords& records) {
    JournalUndoStep step{.target = entry.value(kTarget()).toString(), .ok = true, .message = {}};
    for (const QJsonValue rule : entry.value(kFirewall()).toArray()) {
        const RegistryValue value = valueFromJson(rule.toObject());
        const auto present = records.value(
            RegistryRoot::LocalMachine, kFirewallRules(), RegistryView::Native, value.name);
        if (present.ok()) {
            continue;  // already there: nothing to put back
        }
        if (!records.setValue(
                RegistryRoot::LocalMachine, kFirewallRules(), RegistryView::Native, value)) {
            step.ok = false;
            step.message = QStringLiteral("a rule definition could not be written back");
            return step;
        }
    }
    step.message = QStringLiteral(
        "rule definitions written back; Windows Firewall uses them when it "
        "next starts (restart Windows)");
    return step;
}

JournalUndoStep undoEntry(const QJsonObject& entry,
                          SystemRecords& records,
                          SystemChanges& changes) {
    const QString kind = entry.value(kKind()).toString();
    if (kind == QLatin1String("service")) {
        return undoService(entry, records, changes);
    }
    if (kind == QLatin1String("scheduled_task")) {
        return undoTask(entry, records, changes);
    }
    if (kind == QLatin1String("firewall_rule")) {
        return undoFirewall(entry, records);
    }
    JournalUndoStep step{.target = entry.value(kTarget()).toString(), .ok = false, .message = {}};
    if (entry.contains(kRegistry())) {
        int written = 0;
        step.message = UninstallChangeJournal::restoreRegistryTree(
            records, entry.value(kRegistry()).toObject(), &written);
        step.ok = step.message.isEmpty();
        if (step.ok) {
            step.message = written > 0
                               ? QStringLiteral("%1 registry entries written back").arg(written)
                               : QStringLiteral("already in place: nothing to write back");
        }
        return step;
    }
    step.message = QStringLiteral(
        "a deleted file or folder is not kept by the journal; restore it "
        "from the Recycle Bin if it was sent there");
    return step;
}

}  // namespace

// -- Journal ------------------------------------------------------------------------------------

UninstallChangeJournal::UninstallChangeJournal(no_follow::HeldDirectory folder)
    : m_folder(std::move(folder)) {}

std::expected<std::unique_ptr<UninstallChangeJournal>, QString> UninstallChangeJournal::create(
    const QString& parent_folder) {
    auto parent = no_follow::HeldDirectory::open(parent_folder);
    if (!parent) {
        return std::unexpected(parent.error());
    }
    // Registry exports can hold anything an installer wrote: only administrators, SYSTEM and the
    // account running this may read the journal.
    const LiveSystemRecords records;
    const QString sid = records.currentUserSid();
    if (sid.isEmpty()) {
        return std::unexpected(QStringLiteral("Cannot read this account's identity"));
    }
    const QString sddl =
        QStringLiteral("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%1)").arg(sid);
    auto run = parent->createUniqueChild(QStringLiteral("run-"), sddl);
    if (!run) {
        return std::unexpected(run.error());
    }
    return std::unique_ptr<UninstallChangeJournal>(new UninstallChangeJournal(std::move(*run)));
}

std::expected<std::unique_ptr<UninstallChangeJournal>, QString>
UninstallChangeJournal::createInDataFolder() {
    auto folder = app_paths::openDataSubdirectory(QStringLiteral("uninstall-journal"));
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return create(folder->path());
}

QString UninstallChangeJournal::filePath() const {
    return m_folder.filePath(kJournalName());
}

QString UninstallChangeJournal::write() {
    auto staged = no_follow::StagedFile::create(m_folder, kJournalName());
    if (!staged) {
        return staged.error();
    }
    const QByteArray bytes = QJsonDocument(QJsonObject{
                                               {QStringLiteral("format"), 1},
                                               {QStringLiteral("entries"), m_entries},
                                           })
                                 .toJson(QJsonDocument::Indented);
    if (staged->device().write(bytes) != bytes.size()) {
        return QStringLiteral("the journal could not be written");
    }
    auto published = staged->publish(no_follow::Publish::ReplaceName);
    return published ? QString() : published.error();
}

QString UninstallChangeJournal::recordBefore(const LeftoverItem& item,
                                             const SystemRecords& records) {
    auto recorded = recordForItem(records, item);
    if (!recorded) {
        return recorded.error();
    }
    QJsonObject entry = *recorded;
    entry.insert(kKind(), kindName(item.type));
    entry.insert(kTarget(), item.path);
    entry.insert(kValue(), item.registryValueName);
    entry.insert(kState(), kStatePending());
    entry.insert(kRecordedAt(), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    m_entries.append(entry);
    if (const QString failed = write(); !failed.isEmpty()) {
        m_entries.removeLast();
        return QStringLiteral("the journal could not be written (%1)").arg(failed);
    }
    return {};
}

void UninstallChangeJournal::recordOutcome(bool changed) {
    if (m_entries.isEmpty()) {
        return;
    }
    QJsonObject last = m_entries.last().toObject();
    last.insert(kState(), changed ? kStateDone() : kStateFailed());
    m_entries.replace(m_entries.size() - 1, last);
    (void)write();  // the pending state already says the change may have happened
}

std::expected<QJsonObject, QString> UninstallChangeJournal::exportRegistryTree(
    const SystemRecords& records, const QString& full_key_path) {
    const std::optional<RegistryLocation> location = parseRegistryLocation(full_key_path);
    if (!location || location->path.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("the key path names no registry key"));
    }
    ExportState state{.records = &records, .root = location->root, .keys = {}, .bytes = 0};
    if (const QString failed = exportKey(state, location->path, QString()); !failed.isEmpty()) {
        return std::unexpected(
            QStringLiteral("the key could not be exported first: %1").arg(failed));
    }
    return QJsonObject{
        {QStringLiteral("root"), registryRootName(location->root)},
        {QStringLiteral("path"), location->path},
        {QStringLiteral("keys"), state.keys},
    };
}

QString UninstallChangeJournal::restoreRegistryTree(SystemRecords& records,
                                                    const QJsonObject& tree,
                                                    int* written) {
    const std::optional<RegistryLocation> location =
        parseRegistryLocation(tree.value(QStringLiteral("root")).toString() + QLatin1Char('\\') +
                              tree.value(QStringLiteral("path")).toString());
    if (!location) {
        return QStringLiteral("the journal names no registry key");
    }
    int count = 0;
    for (const QJsonValue key_value : tree.value(QStringLiteral("keys")).toArray()) {
        const QJsonObject key = key_value.toObject();
        const QString relative = key.value(QStringLiteral("path")).toString();
        const QString path = relative.isEmpty() ? location->path
                                                : location->path + QLatin1Char('\\') + relative;
        if (!records.createKey(location->root, path, RegistryView::Native)) {
            return QStringLiteral("%1 could not be created").arg(path);
        }
        if (QString failed = restoreMissingValues(
                records, *location, path, key.value(QStringLiteral("values")).toArray(), count);
            !failed.isEmpty()) {
            return failed;
        }
    }
    if (written != nullptr) {
        *written = count;
    }
    return {};
}

QStringList UninstallChangeJournal::accountsIn(const QString& journal_file) {
    QFile file(journal_file);
    if (file.size() > kMaxJournalBytes || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QStringList accounts;
    const QJsonArray entries =
        QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("entries")).toArray();
    for (const QJsonValue entry : entries) {
        const QString account =
            accountSidOfRegistryPath(entry.toObject().value(kTarget()).toString());
        if (!account.isEmpty() && !accounts.contains(account, Qt::CaseInsensitive)) {
            accounts.append(account);
        }
    }
    return accounts;
}

QVector<JournalUndoStep> UninstallChangeJournal::undo(const QString& journal_file,
                                                      SystemRecords& records,
                                                      SystemChanges& changes) {
    QFile file(journal_file);
    if (file.size() > kMaxJournalBytes || !file.open(QIODevice::ReadOnly)) {
        return {
            {
                .target = journal_file,
                .ok = false,
                .message = QStringLiteral("the journal could not be read"),
            },
        };
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        return {
            {
                .target = journal_file,
                .ok = false,
                .message = QStringLiteral("the journal is not one S.A.K. wrote"),
            },
        };
    }
    const QJsonArray entries = document.object().value(QStringLiteral("entries")).toArray();
    QVector<JournalUndoStep> steps;
    for (qsizetype index = entries.size() - 1; index >= 0; --index) {
        const QJsonObject entry = entries.at(index).toObject();
        if (entry.value(kState()).toString() == kStateFailed()) {
            continue;  // nothing was changed
        }
        steps.append(undoEntry(entry, records, changes));
    }
    return steps;
}

// -- Live service and task changes ----------------------------------------------------------------

bool LiveSystemChanges::serviceExists(const QString& name) const {
    auto* const scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm == nullptr) {
        return true;  // cannot tell: never create a second one over it
    }
    auto* const service =
        OpenServiceW(scm, reinterpret_cast<LPCWSTR>(name.utf16()), SERVICE_QUERY_STATUS);
    const bool exists = service != nullptr || GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST;
    if (service != nullptr) {
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scm);
    return exists;
}

QString LiveSystemChanges::createService(const ServiceDefinition& service) {
    auto* const scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (scm == nullptr) {
        return QStringLiteral("the Service Control Manager refused (error %1)").arg(GetLastError());
    }
    const QString account = service.account.trimmed();
    auto* const created =
        CreateServiceW(scm,
                       reinterpret_cast<LPCWSTR>(service.name.utf16()),
                       reinterpret_cast<LPCWSTR>(service.display_name.utf16()),
                       SERVICE_QUERY_STATUS,
                       service.type,
                       service.start,
                       service.error_control,
                       reinterpret_cast<LPCWSTR>(service.image_path.utf16()),
                       nullptr,
                       nullptr,
                       nullptr,
                       account.isEmpty() ? nullptr : reinterpret_cast<LPCWSTR>(account.utf16()),
                       nullptr);
    const DWORD error = created == nullptr ? GetLastError() : ERROR_SUCCESS;
    if (created != nullptr) {
        CloseServiceHandle(created);
    }
    CloseServiceHandle(scm);
    if (error != ERROR_SUCCESS && error != ERROR_SERVICE_EXISTS) {
        return QStringLiteral("the service could not be created (error %1)").arg(error);
    }
    return {};
}

QString LiveSystemChanges::registerTask(const QString& task_path, const QByteArray& xml) {
    const QString schtasks = system32Path(QStringLiteral("schtasks.exe"));
    if (schtasks.isEmpty()) {
        return QStringLiteral("schtasks.exe could not be found in System32");
    }
    // schtasks reads the definition by name: it is written to this run's own folder, held
    // read-only until schtasks is done (AGENTS.md: a file another program reads by name).
    auto held = app_paths::writeHeldSessionTempFile(
        QStringLiteral("task-%1.xml").arg(no_follow::randomToken()), xml);
    if (!held) {
        return held.error();
    }
    const ProcessResult result = runProcess(schtasks,
                                            {
                                                QStringLiteral("/create"),
                                                QStringLiteral("/tn"),
                                                task_path,
                                                QStringLiteral("/xml"),
                                                QDir::toNativeSeparators(held->second),
                                                QStringLiteral("/f"),
                                            },
                                            kTaskRegisterTimeoutMs);
    const QString file = held->second;
    held->first.reset();
    QFile::remove(file);
    return result.succeeded()
               ? QString()
               : QStringLiteral("schtasks could not register it (exit %1)").arg(result.exit_code);
}

}  // namespace sak
