// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file location_picker.cpp
/// @brief The location row of File Organizer, Duplicate Finder and Advanced Search.

#include "sak/location_picker.h"

#include "sak/combo_add_entry.h"
#include "sak/layout_constants.h"
#include "sak/storage_inventory_worker.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QtConcurrent>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <utility>

namespace sak {

namespace {

/// The item-data role marking a target row (LocationPicker::Entry::Target); the target rows keep
/// their target's id in Qt::UserRole.
constexpr int kEntryRole = Qt::UserRole + 1;

/// The actions' rows, as ComboAddEntry puts them: the Add first, the further action under it, and
/// the separator under both (UI standard section 10).
constexpr int kAddRawOrImageRow = 0;
constexpr int kScanDisksRow = 1;

/// The box: an editable combo that reads the quick targets again as its list opens, and whose wheel
/// scrolls the page rather than changing the location. Up and Down step through it closed as any
/// combo's do: ComboAddEntry disables the action rows while the list is closed, so a step passes
/// over them and never runs one.
class LocationPickerBox final : public QComboBox {
public:
    using QComboBox::QComboBox;

    std::function<void()> about_to_open;

    void showPopup() override {
        if (about_to_open) {
            about_to_open();
        }
        QComboBox::showPopup();
    }

protected:
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

/// A path as compared: forward slashes, cleaned, lower case (Windows paths ignore case).
QString comparablePath(const QString& path) {
    return QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed())).toLower();
}

/// True when @p path is @p root or lies under it; both comparablePath.
bool liesUnder(const QString& path, const QString& root) {
    if (path == root) {
        return true;
    }
    const QString prefix = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
    return path.startsWith(prefix);
}

/// The target whose label @p text is, or else whose root it is; nullptr for none.
const FileManagementTarget* namedTarget(const QString& text,
                                        const QVector<FileManagementTarget>& targets) {
    for (const FileManagementTarget& target : targets) {
        if (QString::compare(target.label, text, Qt::CaseInsensitive) == 0) {
            return &target;
        }
    }
    const QString wanted = comparablePath(text);
    for (const FileManagementTarget& target : targets) {
        if (!target.root_path.isEmpty() && comparablePath(target.root_path) == wanted) {
            return &target;
        }
    }
    return nullptr;
}

/// The deepest local target @p path lies on: a folder in Home is in Home, not just on C:.
const FileManagementTarget* deepestLocalTarget(const QString& path,
                                               const QVector<FileManagementTarget>& targets) {
    const QString wanted = comparablePath(path);
    const FileManagementTarget* deepest = nullptr;
    qsizetype deepest_length = -1;
    for (const FileManagementTarget& target : targets) {
        if (!target.local_file_system || target.root_path.isEmpty()) {
            continue;
        }
        const QString root = comparablePath(target.root_path);
        if (liesUnder(wanted, root) && root.size() > deepest_length) {
            deepest = &target;
            deepest_length = root.size();
        }
    }
    return deepest;
}

bool containsId(const QVector<FileManagementTarget>& targets, const QString& id) {
    return std::ranges::any_of(targets, [&id](const FileManagementTarget& target) {
        return target.id == id;
    });
}

/// "Add raw disk or image...": the dialog File Organizer and Advanced Search each had a copy of.
std::optional<FileManagementTarget> askForRawOrImageTarget(QWidget* parent) {
    QDialog dialog(parent);
    dialog.setWindowTitle(LocationPicker::tr("Add Raw or Image Target"));
    dialog.setMinimumWidth(kDialogWidthLarge);
    auto* layout = new QFormLayout(&dialog);

    auto* path = new QLineEdit(&dialog);
    path->setAccessibleName(LocationPicker::tr("Raw or image target path"));
    auto* browse = new QPushButton(LocationPicker::tr("Browse..."), &dialog);
    browse->setStyleSheet(ui::kSecondaryButtonStyle);
    auto* row = new QHBoxLayout();
    row->addWidget(path, 1);
    row->addWidget(browse);
    layout->addRow(LocationPicker::tr("Target path:"), row);

    auto* file_system = new QComboBox(&dialog);
    file_system->addItems({
        QStringLiteral("ext2"),
        QStringLiteral("ext3"),
        QStringLiteral("ext4"),
        QStringLiteral("HFS+"),
        QStringLiteral("HFSX"),
        QStringLiteral("APFS"),
        QStringLiteral("XFS"),
        QStringLiteral("Btrfs"),
    });
    file_system->setAccessibleName(LocationPicker::tr("Raw or image target file system"));
    layout->addRow(LocationPicker::tr("File system:"), file_system);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(LocationPicker::tr("Add Target"));
    layout->addRow(buttons);
    QObject::connect(
        browse,
        &QPushButton::clicked,
        &dialog,
        [&dialog, path] {
            const QString file = QFileDialog::getOpenFileName(
                &dialog, LocationPicker::tr("Select Raw or Image Target"));
            if (!file.isEmpty()) {
                path->setText(file);
            }
        },
        Qt::QueuedConnection);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted || path->text().trimmed().isEmpty()) {
        return std::nullopt;
    }
    return FileManagementFileSystemBridge::manualTarget(path->text(), file_system->currentText());
}

}  // namespace

LocationPickerSources LocationPickerSources::system() {
    LocationPickerSources sources;
    sources.fast_targets = [] {
        return FileManagementFileSystemBridge::mountedTargets();
    };
    sources.scan_targets = [] {
        const PartitionInventory inventory = StorageInventoryWorker::scanCurrentSystem();
        // A disk whose partitions could not be listed, or a scan that noted warnings, leaves the
        // list incomplete; the status says so rather than a clean "scanned".
        return LocationScanResult{
            .targets = FileManagementFileSystemBridge::targetsFromInventory(inventory),
            .complete = !inventory.hasPartitionEnumerationFailure() && inventory.warnings.isEmpty(),
        };
    };
    sources.add_manual_target = [](QWidget* parent) {
        return askForRawOrImageTarget(parent);
    };
    return sources;
}

LocationPicker::LocationPicker(QWidget* parent)
    : LocationPicker(LocationPickerSources::system(), parent) {}

LocationPicker::LocationPicker(LocationPickerSources sources, QWidget* parent)
    : QWidget(parent), m_sources(std::move(sources)), m_browse_caption(tr("Select Folder")) {
    buildUi();
}

LocationPicker::~LocationPicker() = default;

void LocationPicker::buildUi() {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    row->setSpacing(ui::kSpacingSmall);

    auto* box = new LocationPickerBox(this);
    box->setEditable(true);
    // Typed text is a location, never a new list entry, and is not completed to an entry's text
    // (a typed "S" became "Scan disks...").
    box->setInsertPolicy(QComboBox::NoInsert);
    box->setCompleter(nullptr);
    box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    box->about_to_open = [this] {
        refreshFastTargets();
    };
    box->lineEdit()->setPlaceholderText(tr("Type a folder, or choose a drive or disk"));
    m_box = box;
    row->addWidget(box, 1);

    m_browse = new QPushButton(tr("Browse..."), this);
    m_browse->setStyleSheet(ui::kSecondaryButtonStyle);
    setAccessible(m_browse, tr("Browse for a folder"));
    m_browse->setToolTip(tr("Choose a folder on this PC"));
    row->addWidget(m_browse);

    connect(m_box, &QComboBox::editTextChanged, this, &LocationPicker::onEditTextChanged);
    connect(m_box, &QComboBox::currentIndexChanged, this, &LocationPicker::onIndexChanged);
    connect(m_box, &QComboBox::activated, this, &LocationPicker::onActivated);
    connect(m_browse,
            &QPushButton::clicked,
            this,
            &LocationPicker::onBrowseClicked,
            Qt::QueuedConnection);
    // The actions are the list's top entries, a separator under them: the one drop-down action
    // mechanism (sak/combo_add_entry.h). Choosing one runs it once the list has closed and leaves
    // the location as it was. Installed after onIndexChanged is connected, so an action set as
    // current in code is put back by the picker, which knows a typed location, before the entry
    // looks at it.
    m_actions = ui::ComboAddEntry::install(m_box, tr("+ Add raw disk or image..."), [this] {
        addRawOrImage();
    });
    m_actions->addAction(tr("Scan disks..."), [this] { scanDisks(); });
    rebuildList();
}

void LocationPicker::setAccessibleNames(const QString& name, const QString& description) {
    setAccessible(m_box, name, description);
    m_box->setToolTip(description.isEmpty() ? name : description);
}

void LocationPicker::setBrowseCaption(const QString& caption) {
    m_browse_caption = caption;
}

QComboBox* LocationPicker::box() const {
    return m_box;
}

QPushButton* LocationPicker::browseButton() const {
    return m_browse;
}

bool LocationPicker::isRefreshing() const {
    return m_refreshing;
}

bool LocationPicker::isScanning() const {
    return m_scanning;
}

// ---- Targets ----

void LocationPicker::setFastTargets(const QVector<FileManagementTarget>& targets) {
    m_fast = targets;
    rebuildList();
    // A page opens on its first target, as its target list did.
    if (m_location.isEmpty() && !m_fast.isEmpty()) {
        chooseTarget(0);
    }
}

void LocationPicker::reloadFastTargets() {
    if (m_sources.fast_targets) {
        setFastTargets(m_sources.fast_targets());
    }
}

QVector<FileManagementTarget> LocationPicker::targets() const {
    QVector<FileManagementTarget> all = m_fast;
    for (const auto* group : {&m_scanned, &m_manual}) {
        for (const FileManagementTarget& target : *group) {
            if (!containsId(all, target.id)) {
                all.append(target);
            }
        }
    }
    return all;
}

void LocationPicker::refreshFastTargets() {
    if (m_refreshing || !m_sources.fast_targets) {
        return;
    }
    m_refreshing = true;
    // Off the UI thread: a mounted volume that is slow to answer (a sleeping network drive) must
    // not hold the window while the list opens. The list shows what it had until the answer comes.
    auto* watcher = new QFutureWatcher<QVector<FileManagementTarget>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        m_fast = watcher->result();
        watcher->deleteLater();
        m_refreshing = false;
        rebuildList();
    });
    watcher->setFuture(QtConcurrent::run([source = m_sources.fast_targets] { return source(); }));
}

void LocationPicker::scanDisks() {
    if (m_scanning || !m_sources.scan_targets) {
        return;
    }
    m_scanning = true;
    setScanEntryBusy(true);
    Q_EMIT statusMessage(tr("Scanning disks and partitions..."), 0);
    auto* watcher = new QFutureWatcher<LocationScanResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const LocationScanResult result = watcher->result();
        watcher->deleteLater();
        m_scanning = false;
        m_scanned.clear();
        for (const FileManagementTarget& target : result.targets) {
            if (!containsId(m_fast, target.id)) {
                m_scanned.append(target);
            }
        }
        rebuildList();
        Q_EMIT statusMessage(result.complete
                                 ? tr("Disks and partitions scanned")
                                 : tr("Disks and partitions scanned with warnings; some disks may "
                                      "be missing"),
                             kTimerStatusDefaultMs);
    });
    watcher->setFuture(QtConcurrent::run([source = m_sources.scan_targets] { return source(); }));
}

void LocationPicker::addRawOrImage() {
    if (!m_sources.add_manual_target) {
        return;
    }
    const std::optional<FileManagementTarget> added = m_sources.add_manual_target(this);
    if (!added.has_value()) {
        return;
    }
    m_manual.removeIf(
        [&added](const FileManagementTarget& target) { return target.id == added->id; });
    m_manual.append(*added);
    rebuildList();
    showTarget(*added);
}

// ---- The box ----

void LocationPicker::rebuildList() {
    const QVector<FileManagementTarget> all = targets();
    m_updating = true;
    {
        const QSignalBlocker blocker(m_box);
        // Only the targets are listed again; the actions and their separator stay on top, so the
        // values start at firstValueIndex() (sak/combo_add_entry.h).
        const int first_value = m_actions->firstValueIndex();
        if (m_box->count() > first_value) {
            m_box->model()->removeRows(first_value, m_box->count() - first_value);
        }
        for (const FileManagementTarget& target : all) {
            m_box->addItem(target.label, target.id);
            m_box->setItemData(m_box->count() - 1, static_cast<int>(Entry::Target), kEntryRole);
            m_box->setItemData(m_box->count() - 1, displayText(target), Qt::ToolTipRole);
        }
        m_box->setCurrentIndex(rowOfTarget(m_chosen_id));
        m_box->setEditText(m_location);
    }
    setScanEntryBusy(m_scanning);
    m_updating = false;
    // The list may name the location differently now (a volume gone, a scan's partition).
    applyText(m_location);
}

void LocationPicker::setScanEntryBusy(bool busy) {
    const int row = rowOf(Entry::ScanDisks);
    const auto* model = qobject_cast<QStandardItemModel*>(m_box->model());
    if (row < 0 || model == nullptr || model->item(row) == nullptr) {
        return;
    }
    // Chosen again while it runs, the scan does nothing (scanDisks); ComboAddEntry enables the
    // actions while the list shows, so the row says it is busy rather than graying out.
    m_updating = true;
    model->item(row)->setText(busy ? tr("Scanning disks...") : tr("Scan disks..."));
    m_updating = false;
}

int LocationPicker::rowOf(Entry entry) const {
    for (int row = 0; row < m_box->count(); ++row) {
        if (entryAt(row) == entry) {
            return row;
        }
    }
    return -1;
}

LocationPicker::Entry LocationPicker::entryAt(int row) const {
    if (row < 0 || row >= m_box->count() || m_actions == nullptr) {
        return Entry::None;
    }
    if (m_actions->isActionRow(row)) {
        // ComboAddEntry's rows: the two actions, then the separator (None).
        if (row == kAddRawOrImageRow) {
            return Entry::AddRawOrImage;
        }
        return row == kScanDisksRow ? Entry::ScanDisks : Entry::None;
    }
    const QVariant entry = m_box->itemData(row, kEntryRole);
    return entry.isValid() ? static_cast<Entry>(entry.toInt()) : Entry::None;
}

int LocationPicker::rowOfTarget(const QString& target_id) const {
    if (target_id.isEmpty()) {
        return -1;
    }
    for (int row = 0; row < m_box->count(); ++row) {
        if (entryAt(row) == Entry::Target && m_box->itemData(row).toString() == target_id) {
            return row;
        }
    }
    return -1;
}

bool LocationPicker::isActionText(const QString& text) const {
    constexpr std::array kActionEntries{Entry::ScanDisks, Entry::AddRawOrImage};
    return std::ranges::any_of(kActionEntries, [this, &text](const Entry action) {
        const int row = rowOf(action);
        return row >= 0 && m_box->itemText(row) == text;
    });
}

void LocationPicker::onEditTextChanged(const QString& text) {
    // Passing through an action's row puts its text in the box for a moment; onIndexChanged puts
    // the location back, so it is never read as a location.
    if (m_updating || isActionText(text)) {
        return;
    }
    applyText(text);
}

void LocationPicker::onIndexChanged(int row) {
    if (m_updating || row < 0) {
        return;
    }
    if (entryAt(row) == Entry::Target) {
        const QString id = m_box->itemData(row).toString();
        for (const FileManagementTarget& target : targets()) {
            if (target.id == id) {
                showTarget(target);
                return;
            }
        }
    }
    // An action or the separator is never the chosen value.
    restoreBox();
}

void LocationPicker::onActivated(int row) {
    // An action runs through ComboAddEntry, which takes its click or Return in the open list; an
    // action reached any other way (Return on its text typed in the box) runs nothing.
    if (entryAt(row) == Entry::Target) {
        // The row already current (after a typed path) changes no index; choosing it again
        // still puts its location back.
        onIndexChanged(row);
    }
}

void LocationPicker::restoreBox() {
    m_updating = true;
    {
        const QSignalBlocker blocker(m_box);
        m_box->setCurrentIndex(rowOfTarget(m_chosen_id));
        m_box->setEditText(m_location);
    }
    m_updating = false;
}

void LocationPicker::showTarget(const FileManagementTarget& target) {
    m_chosen_id = target.id;
    const QString text = displayText(target);
    m_updating = true;
    {
        const QSignalBlocker blocker(m_box);
        m_box->setCurrentIndex(rowOfTarget(target.id));
        m_box->setEditText(text);
    }
    m_updating = false;
    applyText(text);
}

void LocationPicker::chooseTarget(int target_index) {
    const QVector<FileManagementTarget> all = targets();
    if (target_index < 0 || target_index >= all.size()) {
        return;
    }
    showTarget(all.at(target_index));
}

void LocationPicker::setLocation(const QString& text) {
    m_updating = true;
    {
        const QSignalBlocker blocker(m_box);
        m_box->setEditText(text);
    }
    m_updating = false;
    applyText(text);
}

void LocationPicker::applyText(const QString& raw) {
    const QString text = raw.trimmed();
    const QVector<FileManagementTarget> all = targets();
    FileManagementTarget next;
    const auto chosen = std::ranges::find_if(all, [this](const FileManagementTarget& target) {
        return target.id == m_chosen_id;
    });
    if (!m_chosen_id.isEmpty() && chosen != all.end() &&
        QString::compare(displayText(*chosen), text, Qt::CaseInsensitive) == 0) {
        next = *chosen;
    } else {
        m_chosen_id.clear();
        next = resolve(text, all);
    }
    const bool location_changed = text != m_location;
    const bool target_changed = next.id != m_current.id || next.root_path != m_current.root_path;
    m_location = text;
    m_current = std::move(next);
    // Browse picks a folder on this PC: not a place inside a raw disk or an image.
    m_browse->setEnabled(m_current.root_path.isEmpty() || m_current.local_file_system);
    if (location_changed || target_changed) {
        Q_EMIT locationChanged();
    }
    if (target_changed) {
        Q_EMIT targetChanged();
    }
}

void LocationPicker::onBrowseClicked() {
    const QString start = m_browse->isEnabled() ? m_location : QString();
    const QString folder = QFileDialog::getExistingDirectory(this,
                                                             m_browse_caption,
                                                             start,
                                                             QFileDialog::ShowDirsOnly |
                                                                 QFileDialog::DontResolveSymlinks);
    if (folder.isEmpty()) {
        return;
    }
    // A Windows folder reads as Windows writes it (review 2, N19).
    setLocation(QDir::toNativeSeparators(folder));
    Q_EMIT locationBrowsed(folder);
}

// ---- The location ----

const FileManagementTarget& LocationPicker::currentTarget() const {
    return m_current;
}

QString LocationPicker::location() const {
    return m_location;
}

QString LocationPicker::workingPath() const {
    if (m_current.root_path.isEmpty() || m_current.local_file_system) {
        return m_location;
    }
    return QStringLiteral("/");
}

QString LocationPicker::displayText(const FileManagementTarget& target) {
    if (target.local_file_system && !target.root_path.isEmpty()) {
        return QDir::toNativeSeparators(target.root_path);
    }
    return target.label;
}

FileManagementTarget LocationPicker::resolve(const QString& text,
                                             const QVector<FileManagementTarget>& targets) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (const FileManagementTarget* named = namedTarget(trimmed, targets)) {
        return *named;
    }
    const QString path = QDir::fromNativeSeparators(trimmed);
    if (!QDir::isAbsolutePath(path)) {
        return {};
    }
    if (const FileManagementTarget* deepest = deepestLocalTarget(trimmed, targets)) {
        return *deepest;
    }
    return FileManagementFileSystemBridge::localTarget(QDir::cleanPath(path));
}

}  // namespace sak
