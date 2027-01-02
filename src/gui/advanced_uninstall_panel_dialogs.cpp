// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_uninstall_panel_dialogs.cpp
/// @brief Dialog implementations for uninstall confirmation, forced uninstall,
///        batch queue management, and program properties

#include "sak/advanced_uninstall_controller.h"
#include "sak/advanced_uninstall_panel.h"
#include "sak/elevation_manager.h"
#include "sak/layout_constants.h"
#include "sak/message_box_helpers.h"
#include "sak/program_enumerator.h"
#include "sak/restore_point_manager.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFont>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTableWidget>
#include <QtConcurrent>
#include <QVBoxLayout>

#include <atomic>
#include <memory>

namespace {

constexpr int kUninstallConfirmMinWidth = 450;
constexpr int kForcedUninstallMinWidth = 480;
constexpr int kBatchUninstallMinWidth = 550;
constexpr int kBatchUninstallMinHeight = 400;
constexpr int kProgramPropertiesMinWidth = 520;
constexpr int kSettingsDialogMinWidth = 520;
constexpr int kDialogStatusTimeoutMs = sak::kTimerStatusMessageMs;
constexpr int kProgramIconPreviewSize = 32;

QString programSourceLabel(sak::ProgramInfo::Source source) {
    switch (source) {
    case sak::ProgramInfo::Source::RegistryHKLM:
        return QObject::tr("Win32 (HKLM)");
    case sak::ProgramInfo::Source::RegistryHKLM_WOW64:
        return QObject::tr("Win32 (WOW64)");
    case sak::ProgramInfo::Source::RegistryHKCU:
        return QObject::tr("Win32 (HKCU)");
    case sak::ProgramInfo::Source::UWP:
        return QObject::tr("UWP App");
    case sak::ProgramInfo::Source::Provisioned:
        return QObject::tr("Provisioned UWP");
    case sak::ProgramInfo::Source::RegistryHKU:
        return QObject::tr("Win32 (another account)");
    }
    return {};
}

QStringList programFlagLabels(const sak::ProgramInfo& program) {
    QStringList flags;
    if (program.isSystemComponent) {
        flags << QObject::tr("System Component");
    }
    if (program.isBloatware) {
        flags << QObject::tr("Potential Bloatware");
    }
    if (program.isOrphaned) {
        flags << QObject::tr("Orphaned");
    }
    return flags;
}

void addUninstallProgramHeader(QDialog* dialog,
                               QVBoxLayout* layout,
                               const sak::ProgramInfo& program) {
    // displayName/publisher come from the uninstall registry keys, and HKCU is writable by a
    // non-admin process, so they are untrusted markup: escape them into the template that wants
    // <b>, and force plain text where the template wants none (see
    // populateProgramPropertiesForm(), which does the same for every other registry field).
    // A word joiner between each "+" and the next keeps "Notepad++" on one line: the line breaker
    // allows a break between them, and the bold name broke into "Notepad+" and "+" (review 2, N8).
    QString shown_name = program.displayName.toHtmlEscaped();
    shown_name.replace(QRegularExpression(QStringLiteral("\\+(?=\\+)")), QStringLiteral("+\u2060"));
    auto* header_label = new QLabel(QObject::tr("Uninstall <b>%1</b>?").arg(shown_name), dialog);
    header_label->setWordWrap(true);
    layout->addWidget(header_label);

    if (program.publisher.isEmpty()) {
        return;
    }

    auto* pub_label = sak::plainTextLabel(QObject::tr("Publisher: %1").arg(program.publisher),
                                          dialog);
    pub_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextSecondary));
    layout->addWidget(pub_label);
}

struct ScanLevelRadioGroup {
    QRadioButton* safe = nullptr;
    QRadioButton* moderate = nullptr;
    QRadioButton* advanced = nullptr;
};

void selectScanLevelRadio(const ScanLevelRadioGroup& radios, sak::ScanLevel default_level) {
    switch (default_level) {
    case sak::ScanLevel::Safe:
        radios.safe->setChecked(true);
        break;
    case sak::ScanLevel::Moderate:
        radios.moderate->setChecked(true);
        break;
    case sak::ScanLevel::Advanced:
        radios.advanced->setChecked(true);
        break;
    }
}

ScanLevelRadioGroup addScanLevelGroup(QDialog* dialog,
                                      QVBoxLayout* layout,
                                      sak::ScanLevel default_level) {
    auto* scan_group = new QGroupBox(QObject::tr("Leftover Scan Level"), dialog);
    auto* scan_layout = new QVBoxLayout(scan_group);
    sak::useGroupBoxPadding(scan_layout);
    ScanLevelRadioGroup radios;
    radios.safe = new QRadioButton(QObject::tr("Safe - Scan common locations only"), dialog);
    radios.moderate =
        new QRadioButton(QObject::tr("Moderate - Scan common + registry (recommended)"), dialog);
    radios.advanced = new QRadioButton(
        QObject::tr("Advanced - Deep scan including services, tasks, firewall rules"), dialog);
    selectScanLevelRadio(radios, default_level);
    scan_layout->addWidget(radios.safe);
    scan_layout->addWidget(radios.moderate);
    scan_layout->addWidget(radios.advanced);
    layout->addWidget(scan_group);
    return radios;
}

sak::ScanLevel selectedScanLevel(const ScanLevelRadioGroup& radios) {
    if (radios.safe->isChecked()) {
        return sak::ScanLevel::Safe;
    }
    if (radios.advanced->isChecked()) {
        return sak::ScanLevel::Advanced;
    }
    return sak::ScanLevel::Moderate;
}

QCheckBox* addRestorePointOption(QDialog* dialog, QVBoxLayout* layout, bool auto_restore_point) {
    auto* restore_check = new QCheckBox(QObject::tr("Create system restore point before uninstall"),
                                        dialog);
    restore_check->setChecked(auto_restore_point);
    if (!sak::ElevationManager::isElevated()) {
        restore_check->setToolTip(QObject::tr(
            "Requires administrator privileges. Run S.A.K. as administrator to enable."));
        restore_check->setEnabled(false);
        restore_check->setChecked(false);
    }
    layout->addWidget(restore_check);
    return restore_check;
}

QCheckBox* addAutoCleanOption(QWidget* parent, QVBoxLayout* layout, bool auto_clean_safe) {
    auto* auto_clean_check = new QCheckBox(QObject::tr("Automatically clean safe leftover items"),
                                           parent);
    auto_clean_check->setChecked(auto_clean_safe);
    layout->addWidget(auto_clean_check);
    return auto_clean_check;
}

QCheckBox* addSettingsAutoCleanupGroup(QDialog* dialog, QVBoxLayout* layout, bool auto_clean_safe) {
    auto* group = new QGroupBox(QObject::tr("Automatic Cleanup"), dialog);
    auto* group_layout = new QVBoxLayout(group);
    sak::useGroupBoxPadding(group_layout);
    QCheckBox* auto_clean_check = addAutoCleanOption(group, group_layout, auto_clean_safe);
    auto_clean_check->setToolTip(QObject::tr(
        "Sets the default for uninstall confirmations. Automatic cleanup only selects Safe files "
        "and folders that can be sent to the Recycle Bin."));
    layout->addWidget(group);
    return auto_clean_check;
}

QDialogButtonBox* addUninstallConfirmationButtons(QDialog* dialog, QVBoxLayout* layout) {
    auto* button_box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                            dialog);
    button_box->button(QDialogButtonBox::Ok)->setText(QObject::tr("Uninstall"));
    // Removing a program is destructive, as Force Uninstall and Batch Uninstall are, and their
    // buttons are the danger tone; this one alone was primary blue (review 2, N8).
    button_box->button(QDialogButtonBox::Ok)->setStyleSheet(sak::ui::kDangerButtonStyle);
    layout->addWidget(button_box);
    QObject::connect(button_box, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(button_box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    return button_box;
}

QLabel* addForcedUninstallWarning(QDialog* dialog, QVBoxLayout* layout) {
    auto* warning_label = new QLabel(QString::fromLatin1(sak::ui::kHtmlBoldColor)
                                         .arg(sak::ui::htmlColor(sak::ui::kColorWarning),
                                              QObject::tr("Forced Uninstall")),
                                     dialog);
    layout->addWidget(warning_label);
    return warning_label;
}

QLabel* addForcedUninstallDescription(QDialog* dialog,
                                      QVBoxLayout* layout,
                                      const sak::ProgramInfo& program) {
    auto* desc_label =
        // Rich text (for the bold name) ignores line breaks, so the bullets ran into one line.
        new QLabel(QObject::tr("<p>This will skip the native uninstaller for <b>%1</b> and attempt "
                               "to remove all traces directly.</p>"
                               "<p>Use this when:</p>"
                               "<ul><li>The native uninstaller is broken or missing</li>"
                               "<li>The program won't uninstall normally</li>"
                               "<li>You want to perform a deep clean</li></ul>"
                               "<p>A complete leftover scan will be performed after removal.</p>")
                       .arg(program.displayName.toHtmlEscaped()),
                   dialog);
    desc_label->setWordWrap(true);
    layout->addWidget(desc_label);
    return desc_label;
}

struct ForcedUninstallScanRadios {
    QRadioButton* moderate = nullptr;
    QRadioButton* advanced = nullptr;
};

ForcedUninstallScanRadios addForcedUninstallScanGroup(QDialog* dialog, QVBoxLayout* layout) {
    auto* scan_group = new QGroupBox(QObject::tr("Scan Level"), dialog);
    auto* scan_layout = new QVBoxLayout(scan_group);
    sak::useGroupBoxPadding(scan_layout);

    ForcedUninstallScanRadios radios;
    radios.moderate = new QRadioButton(QObject::tr("Moderate - Registry + file system scan"),
                                       dialog);
    radios.advanced = new QRadioButton(
        QObject::tr("Advanced - Deep scan including system objects (recommended)"), dialog);
    radios.advanced->setChecked(true);

    scan_layout->addWidget(radios.moderate);
    scan_layout->addWidget(radios.advanced);
    layout->addWidget(scan_group);
    return radios;
}

QCheckBox* addForcedUninstallRestoreOption(QDialog* dialog, QVBoxLayout* layout) {
    auto* restore_check =
        new QCheckBox(QObject::tr("Create system restore point before forced removal"), dialog);
    restore_check->setChecked(true);

    if (!sak::ElevationManager::isElevated()) {
        restore_check->setEnabled(false);
        restore_check->setChecked(false);
        restore_check->setToolTip(QObject::tr("Requires administrator privileges."));
    }

    layout->addWidget(restore_check);
    return restore_check;
}

QDialogButtonBox* addForcedUninstallButtons(QDialog* dialog, QVBoxLayout* layout) {
    auto* button_box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                            dialog);
    auto* ok_btn = button_box->button(QDialogButtonBox::Ok);
    ok_btn->setText(QObject::tr("Force Uninstall"));
    ok_btn->setStyleSheet(sak::ui::kDangerButtonStyle);
    layout->addWidget(button_box);

    QObject::connect(button_box, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(button_box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    return button_box;
}

sak::ScanLevel selectedForcedUninstallScanLevel(const ForcedUninstallScanRadios& radios) {
    return radios.advanced->isChecked() ? sak::ScanLevel::Advanced : sak::ScanLevel::Moderate;
}

}  // namespace

namespace sak {

// -- Uninstall Confirmation Dialog -------------------------------------------

void AdvancedUninstallPanel::showUninstallConfirmation(const ProgramInfo& program) {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Uninstall Program"));
    dialog.setMinimumWidth(kUninstallConfirmMinWidth);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setSpacing(ui::kSpacingLarge);

    addUninstallProgramHeader(&dialog, layout, program);
    const ScanLevelRadioGroup scan_radios =
        addScanLevelGroup(&dialog, layout, m_controller->defaultScanLevel());
    const QCheckBox* restore_check =
        addRestorePointOption(&dialog, layout, m_controller->autoRestorePoint());
    const QCheckBox* auto_clean_check =
        addAutoCleanOption(&dialog, layout, m_controller->autoCleanSafe());
    addUninstallConfirmationButtons(&dialog, layout);

    if (dialog.exec() == QDialog::Accepted) {
        m_controller->uninstallProgram(program,
                                       selectedScanLevel(scan_radios),
                                       restore_check->isChecked(),
                                       auto_clean_check->isChecked());
    }
}

// -- Forced Uninstall Dialog -------------------------------------------------

void AdvancedUninstallPanel::showForcedUninstallDialog(const ProgramInfo& program) {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Forced Uninstall"));
    dialog.setMinimumWidth(kForcedUninstallMinWidth);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setSpacing(ui::kSpacingLarge);

    addForcedUninstallWarning(&dialog, layout);
    addForcedUninstallDescription(&dialog, layout, program);
    const ForcedUninstallScanRadios scan_radios = addForcedUninstallScanGroup(&dialog, layout);
    const QCheckBox* restore_check = addForcedUninstallRestoreOption(&dialog, layout);
    addForcedUninstallButtons(&dialog, layout);

    if (dialog.exec() == QDialog::Accepted) {
        m_controller->forceUninstall(program,
                                     selectedForcedUninstallScanLevel(scan_radios),
                                     restore_check->isChecked());
    }
}

// -- Batch Uninstall Dialog --------------------------------------------------

void AdvancedUninstallPanel::populateBatchUninstallQueueList(
    const QVector<UninstallQueueItem>& queue,
    QListWidget* queue_list,
    qint64* total_bytes_out) const {
    qint64 total_bytes = 0;
    for (const auto& item : queue) {
        QString text = item.program.displayName;
        if (!item.program.displayVersion.isEmpty()) {
            text += " (" + item.program.displayVersion + ")";
        }
        if (item.program.estimatedSizeKB > 0) {
            text += " - " + formatSize(item.program.estimatedSizeKB * sak::kBytesPerKB);
            total_bytes += item.program.estimatedSizeKB * sak::kBytesPerKB;
        }
        queue_list->addItem(text);
    }

    *total_bytes_out = total_bytes;
}

void AdvancedUninstallPanel::wireBatchUninstallQueueActions(const BatchQueueWidgets& widgets,
                                                            QDialog* dialog) {
    connect(widgets.queue_list,
            &QListWidget::currentRowChanged,
            widgets.remove_btn,
            [remove_btn = widgets.remove_btn](int row) { remove_btn->setEnabled(row >= 0); });

    connect(widgets.remove_btn, &QPushButton::clicked, dialog, [this, w = widgets]() {
        const int row = w.queue_list->currentRow();
        if (row < 0) {
            return;
        }

        if (!m_controller->removeFromQueue(row)) {
            return;
        }
        delete w.queue_list->takeItem(row);

        w.header_label->setText(
            tr("<b>Batch Uninstall Queue</b> - %1")
                .arg(countOf(w.queue_list->count(), tr("program"), tr("programs"))));

        qint64 new_total = 0;
        for (const auto& qi : m_controller->queue()) {
            new_total += qi.program.estimatedSizeKB * sak::kBytesPerKB;
        }
        w.total_label->setText(totalSizeText(new_total));
    });

    connect(widgets.clear_btn, &QPushButton::clicked, dialog, [this, dialog]() {
        if (m_controller->clearQueue()) {
            dialog->reject();
        }
    });
}

void AdvancedUninstallPanel::addBatchUninstallQueueActions(QDialog* dialog,
                                                           QVBoxLayout* layout,
                                                           qint64 total_size,
                                                           BatchQueueWidgets* widgets) const {
    auto* action_row = new QHBoxLayout();
    // Start Batch Uninstall is the dialog's one strong button; these edit the queue (review 3,
    // X10: both were primary beside it).
    widgets->remove_btn = new QPushButton(tr("Remove Selected"), dialog);
    widgets->remove_btn->setEnabled(false);
    widgets->remove_btn->setStyleSheet(ui::kSecondaryButtonStyle);
    action_row->addWidget(widgets->remove_btn);

    widgets->clear_btn = new QPushButton(tr("Clear Queue"), dialog);
    widgets->clear_btn->setStyleSheet(ui::kSecondaryButtonStyle);
    action_row->addWidget(widgets->clear_btn);

    action_row->addStretch();

    widgets->total_label = new QLabel(totalSizeText(total_size), dialog);
    widgets->total_label->setStyleSheet(
        ui::fontWeightAndColorStyle(ui::kFontWeightBold, ui::kColorTextSecondary));
    action_row->addWidget(widgets->total_label);

    layout->addLayout(action_row);
}

QCheckBox* AdvancedUninstallPanel::addBatchUninstallOptions(QDialog* dialog,
                                                            QVBoxLayout* layout) const {
    auto* restore_check = new QCheckBox(tr("Create single restore point before batch"), dialog);
    restore_check->setChecked(m_controller->autoRestorePoint());

    const bool elevated = ElevationManager::isElevated();
    if (!elevated) {
        restore_check->setEnabled(false);
        restore_check->setChecked(false);
        restore_check->setToolTip(tr("Requires administrator privileges."));
    }
    layout->addWidget(restore_check);

    auto* note_label = new QLabel(tr("Programs will be uninstalled sequentially. You may cancel "
                                     "the batch at any time - remaining programs will be skipped."),
                                  dialog);
    note_label->setWordWrap(true);
    note_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    layout->addWidget(note_label);

    return restore_check;
}

QDialogButtonBox* AdvancedUninstallPanel::addBatchUninstallButtons(QDialog* dialog,
                                                                   QVBoxLayout* layout) const {
    auto* button_box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                            dialog);
    auto* start_btn = button_box->button(QDialogButtonBox::Ok);
    start_btn->setText(tr("Start Batch Uninstall"));
    start_btn->setStyleSheet(ui::kDangerButtonStyle);
    layout->addWidget(button_box);
    return button_box;
}

void AdvancedUninstallPanel::showBatchUninstallDialog() {
    const auto queue = m_controller->queue();
    if (queue.isEmpty()) {
        Q_EMIT statusMessage(tr("Batch queue is empty."), kDialogStatusTimeoutMs);
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Batch Uninstall"));
    dialog.setMinimumSize(kBatchUninstallMinWidth, kBatchUninstallMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setSpacing(ui::kSpacingLarge);

    auto* header_label = new QLabel(tr("<b>Batch Uninstall Queue</b> - %1")
                                        .arg(countOf(queue.size(), tr("program"), tr("programs"))),
                                    &dialog);
    layout->addWidget(header_label);

    // Queue list
    auto* queue_list = new QListWidget(&dialog);
    queue_list->setSelectionMode(QAbstractItemView::SingleSelection);

    qint64 total_size = 0;
    populateBatchUninstallQueueList(queue, queue_list, &total_size);
    layout->addWidget(queue_list, 1);

    BatchQueueWidgets queue_widgets{.queue_list = queue_list,
                                    .header_label = header_label,
                                    .total_label = nullptr,
                                    .remove_btn = nullptr,
                                    .clear_btn = nullptr};
    addBatchUninstallQueueActions(&dialog, layout, total_size, &queue_widgets);

    auto* restore_check = addBatchUninstallOptions(&dialog, layout);
    auto* button_box = addBatchUninstallButtons(&dialog, layout);

    wireBatchUninstallQueueActions(queue_widgets, &dialog);

    connect(button_box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(button_box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted) {
        if (m_controller->queue().isEmpty()) {
            Q_EMIT statusMessage(tr("Batch queue is empty."), kDialogStatusTimeoutMs);
            return;
        }
        logMessage(QString("Starting batch uninstall of %1...")
                       .arg(countOf(m_controller->queue().size(),
                                    QStringLiteral("program"),
                                    QStringLiteral("programs"))));
        if (!m_controller->startBatchUninstall(restore_check->isChecked())) {
            return;
        }
    }
}

// -- Program Properties Dialog -----------------------------------------------

void AdvancedUninstallPanel::populateProgramPropertiesForm(const ProgramInfo& program,
                                                           QWidget* scroll_widget,
                                                           QFormLayout* form_layout) const {
    // Every `value` below is a raw uninstall-registry string (name, publisher, install location,
    // uninstall command, ...), and HKCU is writable without elevation, so the value label must
    // show it verbatim instead of letting QLabel auto-detect markup inside it. Only `label` --
    // always a tr() literal from this function -- is allowed to carry markup.
    const auto add_row = [&](const QString& label, const QString& value) {
        if (value.isEmpty()) {
            return;
        }
        auto* value_label = sak::plainTextLabel(value, scroll_widget);
        value_label->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                             Qt::TextSelectableByKeyboard);
        value_label->setWordWrap(true);
        form_layout->addRow(new QLabel(QString("<b>%1:</b>").arg(label), scroll_widget),
                            value_label);
    };

    if (!program.cachedImage.isNull()) {
        auto* icon_label = new QLabel(scroll_widget);
        icon_label->setPixmap(QPixmap::fromImage(program.cachedImage)
                                  .scaled(kProgramIconPreviewSize,
                                          kProgramIconPreviewSize,
                                          Qt::KeepAspectRatio,
                                          Qt::SmoothTransformation));
        form_layout->addRow(icon_label);
    }

    add_row(tr("Name"), program.displayName);
    add_row(tr("Publisher"), program.publisher);
    add_row(tr("Version"), program.displayVersion);
    add_row(tr("Install Date"), program.installDate);
    add_row(tr("Install Location"), program.installLocation);

    if (program.estimatedSizeKB > 0) {
        add_row(tr("Estimated Size"), formatSize(program.estimatedSizeKB * sak::kBytesPerKB));
    }

    add_row(tr("Source"), programSourceLabel(program.source));

    const QStringList flags = programFlagLabels(program);
    if (!flags.isEmpty()) {
        add_row(tr("Flags"), flags.join(", "));
    }

    form_layout->addRow(
        new QLabel(QString("<br><b>%1</b>").arg(tr("Technical Details")), scroll_widget));

    // Commands, keys and package names are one long token: a wrapping label broke "Notepad++" into
    // "Notepad+" and a lone "+" (review 2, N7). Each sits in a read-only field on one line, whole,
    // selectable and copyable exactly as Windows holds it.
    const auto add_token_row = [&](const QString& label, const QString& value) {
        if (value.isEmpty()) {
            return;
        }
        auto* field = new QLineEdit(value, scroll_widget);
        field->setReadOnly(true);
        field->setCursorPosition(0);
        field->setToolTip(value);
        field->setAccessibleName(label);
        form_layout->addRow(new QLabel(QString("<b>%1:</b>").arg(label), scroll_widget), field);
    };
    add_token_row(tr("Uninstall Command"), program.uninstallString);
    add_token_row(tr("Quiet Uninstall"), program.quietUninstallString);
    add_token_row(tr("Modify Path"), program.modifyPath);
    add_token_row(tr("Registry Key"), program.registryKeyPath);
    add_token_row(tr("Package Family"), program.packageFamilyName);
    add_token_row(tr("Package Full Name"), program.packageFullName);
}

void AdvancedUninstallPanel::addInstallFolderSizeRow(const ProgramInfo& program,
                                                     QDialog* dialog,
                                                     QFormLayout* form_layout) {
    // The program list shows the installer's EstimatedSize; walking the folder is something the
    // user asks for, for this one program. Never offered for a remote or device location.
    const QString location = program.installLocation.trimmed();
    if (!ProgramEnumerator::isLocalInstallFolder(location)) {
        return;
    }
    const QString key = QDir::cleanPath(location).toLower();
    auto* row = new QWidget(dialog);
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    auto* value = new QLabel(row);
    auto* measure = new QPushButton(row);
    measure->setAccessibleName(tr("Measure install folder size"));
    row_layout->addWidget(value, 1);
    row_layout->addWidget(measure);
    const auto cached = m_install_folder_bytes.constFind(key);
    if (cached == m_install_folder_bytes.cend()) {
        value->setText(tr("Not measured"));
    } else {
        value->setText(*cached > 0 ? formatSize(*cached) : tr("Empty"));
    }
    measure->setText(cached != m_install_folder_bytes.cend() ? tr("Measure Again") : tr("Measure"));

    // Closing the dialog stops a walk still in progress.
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    connect(dialog, &QObject::destroyed, [cancelled]() { cancelled->store(true); });
    connect(measure,
            &QPushButton::clicked,
            dialog,
            [this, dialog, value, measure, location, key, cancelled]() {
                measure->setEnabled(false);
                value->setText(tr("Measuring..."));
                auto* watcher = new QFutureWatcher<qint64>(dialog);
                connect(watcher,
                        &QFutureWatcher<qint64>::finished,
                        dialog,
                        [this, watcher, value, measure, key]() {
                            const qint64 bytes = watcher->result();
                            watcher->deleteLater();
                            m_install_folder_bytes.insert(key, bytes);
                            value->setText(bytes > 0 ? formatSize(bytes) : tr("Empty"));
                            measure->setText(tr("Measure Again"));
                            measure->setEnabled(true);
                        });
                watcher->setFuture(QtConcurrent::run([location, cancelled]() {
                    return ProgramEnumerator::measureFolderBytes(location, [cancelled]() {
                        return cancelled->load();
                    });
                }));
            });
    form_layout->addRow(new QLabel(QString("<b>%1:</b>").arg(tr("Install Folder Size")), dialog),
                        row);
}

void AdvancedUninstallPanel::showProgramProperties(const ProgramInfo& program) {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Program Properties - %1").arg(program.displayName));
    dialog.setMinimumWidth(kProgramPropertiesMinWidth);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setSpacing(ui::kSpacingLarge);

    // Scroll area for properties
    auto* scroll_area = new QScrollArea(&dialog);
    scroll_area->setWidgetResizable(true);
    auto* scroll_widget = new QWidget(scroll_area);
    auto* form_layout = new QFormLayout(scroll_widget);
    form_layout->setSpacing(ui::kSpacingSmall);
    form_layout->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    scroll_area->setWidget(scroll_widget);

    populateProgramPropertiesForm(program, scroll_widget, form_layout);
    addInstallFolderSizeRow(program, &dialog, form_layout);

    layout->addWidget(scroll_area, 1);

    // Close button
    auto* button_box = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    layout->addWidget(button_box);

    connect(button_box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    dialog.exec();
}

// -- Settings Dialog ---------------------------------------------------------

QCheckBox* AdvancedUninstallPanel::addSettingsSelectionGroup(QDialog* dialog,
                                                             QVBoxLayout* layout) const {
    auto* group = new QGroupBox(tr("Leftover Selection"), dialog);
    auto* group_layout = new QVBoxLayout(group);
    sak::useGroupBoxPadding(group_layout);

    auto* select_all_check =
        new QCheckBox(tr("Select all leftovers by default (instead of safe only)"), dialog);
    select_all_check->setChecked(m_controller->selectAllByDefault());
    select_all_check->setToolTip(
        tr("When enabled, all leftover items are pre-selected after scanning. "
           "Otherwise, only items classified as Safe are selected."));
    group_layout->addWidget(select_all_check);

    layout->addWidget(group);
    return select_all_check;
}

QCheckBox* AdvancedUninstallPanel::addSettingsDeletionGroup(QDialog* dialog,
                                                            QVBoxLayout* layout) const {
    auto* group = new QGroupBox(tr("Deletion Behavior"), dialog);
    auto* group_layout = new QVBoxLayout(group);
    sak::useGroupBoxPadding(group_layout);

    auto* recycle_bin_check =
        new QCheckBox(tr("Delete to Recycle Bin instead of permanent deletion"), dialog);
    recycle_bin_check->setChecked(m_controller->useRecycleBin());
    recycle_bin_check->setToolTip(
        tr("When enabled, files and folders are sent to the Recycle Bin, "
           "allowing recovery. Registry entries and services are always "
           "removed permanently."));
    group_layout->addWidget(recycle_bin_check);

    auto* recycle_bin_note =
        new QLabel(tr("Note: Registry keys, services, scheduled tasks, and firewall "
                      "rules are always removed permanently regardless of this setting."),
                   dialog);
    recycle_bin_note->setWordWrap(true);
    recycle_bin_note->setStyleSheet(
        sak::ui::textColorAndFontSizeStyle(sak::ui::kColorTextMuted, sak::ui::kFontSizeSmall));
    group_layout->addWidget(recycle_bin_note);

    layout->addWidget(group);
    return recycle_bin_check;
}

QCheckBox* AdvancedUninstallPanel::addSettingsRestorePointGroup(QDialog* dialog,
                                                                QVBoxLayout* layout) const {
    auto* group = new QGroupBox(tr("System Protection"), dialog);
    auto* group_layout = new QVBoxLayout(group);
    sak::useGroupBoxPadding(group_layout);

    auto* restore_point_check = new QCheckBox(tr("Create a restore point before uninstall"),
                                              dialog);
    restore_point_check->setChecked(m_controller->autoRestorePoint());
    restore_point_check->setToolTip(
        tr("When enabled, a Windows System Restore point is created before "
           "running the uninstaller. Requires administrator privileges."));

    const bool elevated = ElevationManager::isElevated();
    if (!elevated) {
        restore_point_check->setEnabled(false);
        restore_point_check->setChecked(false);
        restore_point_check->setToolTip(tr("Requires administrator privileges."));
    }

    group_layout->addWidget(restore_point_check);
    layout->addWidget(group);
    return restore_point_check;
}

void AdvancedUninstallPanel::addSettingsScanLevelGroup(QDialog* dialog,
                                                       QVBoxLayout* layout,
                                                       QRadioButton*& safe_radio,
                                                       QRadioButton*& moderate_radio,
                                                       QRadioButton*& advanced_radio) const {
    auto* group = new QGroupBox(tr("Default Scan Level"), dialog);
    auto* group_layout = new QVBoxLayout(group);
    sak::useGroupBoxPadding(group_layout);

    safe_radio = new QRadioButton(tr("Safe - Only obvious leftovers in known locations (fast)"),
                                  dialog);
    moderate_radio = new QRadioButton(
        tr("Moderate - Extended scanning with pattern matching (recommended)"), dialog);
    advanced_radio =
        new QRadioButton(tr("Advanced - Deep scan including services, tasks, firewall rules, "
                            "startup entries"),
                         dialog);

    switch (m_controller->defaultScanLevel()) {
    case ScanLevel::Safe:
        safe_radio->setChecked(true);
        break;
    case ScanLevel::Moderate:
        moderate_radio->setChecked(true);
        break;
    case ScanLevel::Advanced:
        advanced_radio->setChecked(true);
        break;
    }

    group_layout->addWidget(safe_radio);
    group_layout->addWidget(moderate_radio);
    group_layout->addWidget(advanced_radio);
    layout->addWidget(group);
}

QCheckBox* AdvancedUninstallPanel::addSettingsDisplayGroup(QDialog* dialog,
                                                           QVBoxLayout* layout) const {
    auto* group = new QGroupBox(tr("Display"), dialog);
    auto* group_layout = new QVBoxLayout(group);
    sak::useGroupBoxPadding(group_layout);

    auto* system_components_check = new QCheckBox(tr("Show system components in program list"),
                                                  dialog);
    system_components_check->setChecked(m_controller->showSystemComponents());
    system_components_check->setToolTip(
        tr("When enabled, programs marked as system components are shown "
           "in the program list. These are typically Windows components."));
    group_layout->addWidget(system_components_check);

    layout->addWidget(group);
    return system_components_check;
}

void AdvancedUninstallPanel::showSettingsDialog() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Advanced Uninstall Settings"));
    dialog.setMinimumWidth(kSettingsDialogMinWidth);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setSpacing(ui::kSpacingLarge);

    auto* select_all_check = addSettingsSelectionGroup(&dialog, layout);
    auto* recycle_bin_check = addSettingsDeletionGroup(&dialog, layout);
    auto* restore_point_check = addSettingsRestorePointGroup(&dialog, layout);
    auto* auto_clean_check =
        addSettingsAutoCleanupGroup(&dialog, layout, m_controller->autoCleanSafe());

    QRadioButton* safe_radio = nullptr;
    QRadioButton* moderate_radio = nullptr;
    QRadioButton* advanced_radio = nullptr;
    addSettingsScanLevelGroup(&dialog, layout, safe_radio, moderate_radio, advanced_radio);

    auto* system_components_check = addSettingsDisplayGroup(&dialog, layout);

    auto* button_box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                            &dialog);
    button_box->button(QDialogButtonBox::Ok)->setText(tr("Save Settings"));
    layout->addWidget(button_box);

    connect(button_box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(button_box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    m_controller->setSelectAllByDefault(select_all_check->isChecked());
    m_controller->setUseRecycleBin(recycle_bin_check->isChecked());
    m_controller->setAutoCleanSafe(auto_clean_check->isChecked());
    // Preserve the stored restore-point preference when unelevated: addSettingsRestorePointGroup
    // force-unchecked and disabled the box because restore points require admin, so its state does
    // NOT reflect the user's intent. Writing it would silently wipe a previously-enabled
    // preference just because Settings was opened without elevation.
    if (ElevationManager::isElevated()) {
        m_controller->setAutoRestorePoint(restore_point_check->isChecked());
    }

    ScanLevel scan_level = ScanLevel::Safe;
    if ((advanced_radio != nullptr) && advanced_radio->isChecked()) {
        scan_level = ScanLevel::Advanced;
    }
    if ((moderate_radio != nullptr) && moderate_radio->isChecked()) {
        scan_level = ScanLevel::Moderate;
    }
    m_controller->setDefaultScanLevel(scan_level);

    m_controller->setShowSystemComponents(system_components_check->isChecked());
    if (!m_controller->saveSettings()) {
        sak::showWarningLogged(
            this,
            tr("Settings Not Saved"),
            tr("Advanced Uninstall settings could not be written. Review the log and retry."));
        return;
    }
    Q_EMIT statusMessage(tr("Settings saved."), kDialogStatusTimeoutMs);
}

}  // namespace sak
