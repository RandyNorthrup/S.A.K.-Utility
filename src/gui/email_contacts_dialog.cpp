// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_contacts_dialog.cpp
/// @brief Address book modal implementation

#include "sak/email_contacts_dialog.h"

#include "sak/busy_feedback.h"
#include "sak/email_constants.h"
#include "sak/email_inspector_controller.h"
#include "sak/email_safe_text_browser.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

namespace sak {

// ============================================================================
// Column indices for the contact table
// ============================================================================

enum ContactColumn {
    ColName = 0,
    ColEmail,
    ColCompany,
    ColPhone,
    ColCount,
};

namespace {
// Hard ceilings so a hostile PST/OST (untrusted on-disk bytes) cannot exhaust memory
// through the address book. Real contact folders are far smaller than these.
constexpr int kMaxContactsPerFolder = 2000;
constexpr int kMaxTotalContacts = 100'000;
constexpr int kMaxContactFieldChars = 100'000;

// Bound a free-form contact field before it is HTML-escaped and rendered, so a single
// oversized property cannot force multiple full-size allocations in the UI process.
QString clampContactField(const QString& value) {
    if (value.size() <= kMaxContactFieldChars) {
        return value;
    }
    return value.left(kMaxContactFieldChars) + QStringLiteral("...");
}
}  // namespace

// ============================================================================
// Construction
// ============================================================================

EmailContactsDialog::EmailContactsDialog(::EmailInspectorController* controller,
                                         const QVector<uint64_t>& contact_folder_ids,
                                         QWidget* parent)
    : QDialog(parent), m_controller(controller), m_folder_ids(contact_folder_ids) {
    setWindowTitle(tr("Address Book - Contacts"));
    setModal(true);
    resize(kWizardLargeWidth, kWizardLargeHeight);

    // Debounce search input -- refilter at most once every 150 ms while
    // the user is typing to avoid O(N) scans on every keystroke.
    constexpr int kSearchDebounceMs = 150;
    m_search_timer = new QTimer(this);
    m_search_timer->setSingleShot(true);
    m_search_timer->setInterval(kSearchDebounceMs);
    connect(m_search_timer, &QTimer::timeout, this, [this] {
        filterContacts(m_pending_search_text);
    });

    setupUi();
    loadContacts();
}

EmailContactsDialog::~EmailContactsDialog() {
    // The read holds nothing of this dialog: ask it to stop and do not wait.
    if (m_reading && m_controller != nullptr) {
        m_controller->stopFolderRead();
    }
}

// ============================================================================
// UI Setup
// ============================================================================

void EmailContactsDialog::setupHeader(QVBoxLayout* layout) {
    auto* heading = new QLabel(tr("Address Book"), this);
    heading->setStyleSheet(ui::fontSizeWeightColorStyle(
        ui::kFontSizeSection, ui::kFontWeightSemibold, ui::kColorTextHeading));
    layout->addWidget(heading);

    auto* search_row = new QHBoxLayout();
    m_search_edit = new QLineEdit(this);
    m_search_edit->setAccessibleName(tr("Search contacts"));
    m_search_edit->setPlaceholderText(tr("Search contacts by name, email, or company..."));
    m_search_edit->setClearButtonEnabled(true);
    connect(
        m_search_edit, &QLineEdit::textChanged, this, &EmailContactsDialog::onSearchTextChanged);
    search_row->addWidget(m_search_edit);
    layout->addLayout(search_row);
}

void EmailContactsDialog::setupContactSplitter(QVBoxLayout* layout) {
    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);

    m_contact_table = new QTableWidget(this);
    m_contact_table->setAccessibleName(tr("Contacts"));
    m_contact_table->setColumnCount(ColCount);
    m_contact_table->setHorizontalHeaderLabels(
        {tr("Name"), tr("Email"), tr("Company"), tr("Phone")});
    m_contact_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_contact_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_contact_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_contact_table->setSortingEnabled(true);
    // Name, Company and Phone take what they hold and Email the rest, eliding a long address:
    // fixed widths that added up to more than the list's pane put Company behind a scroll bar
    // ("Harbor La", review 2). The full address is in the detail pane beside the list.
    QHeaderView* header = m_contact_table->horizontalHeader();
    header->setSectionResizeMode(ColName, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ColEmail, QHeaderView::Stretch);
    header->setSectionResizeMode(ColCompany, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ColPhone, QHeaderView::ResizeToContents);
    m_contact_table->verticalHeader()->setVisible(false);
    connect(
        m_contact_table, &QTableWidget::cellClicked, this, &EmailContactsDialog::onContactSelected);
    m_splitter->addWidget(m_contact_table);

    // Detail panel
    // The card is S.A.K.'s template with every contact field escaped; the browser still
    // loads no resource (no file: or remote image), like every mail view.
    m_detail_browser = new EmailSafeTextBrowser(this);
    m_detail_browser->setAccessibleName(tr("Contact details"));
    m_detail_browser->setOpenExternalLinks(false);
    m_detail_browser->setMinimumWidth(email::kContactsDetailMinWidth);
    m_detail_browser->setPlaceholderText(tr("Select a contact to view details"));
    m_splitter->addWidget(m_detail_browser);
    m_splitter->setSizes({email::kContactsListPaneWidth, email::kContactsDetailPaneWidth});
    layout->addWidget(m_splitter, 1);
}

void EmailContactsDialog::setupButtonRow(QVBoxLayout* layout) {
    auto* button_row = new QHBoxLayout();

    m_export_vcf_button = new QPushButton(tr("Export VCF"), this);
    m_export_vcf_button->setToolTip(tr("Export all contacts as vCard (.vcf) files"));
    m_export_vcf_button->setStyleSheet(ui::kPrimaryButtonStyle);
    connect(m_export_vcf_button,
            &QPushButton::clicked,
            this,
            &EmailContactsDialog::onExportVcfClicked,
            Qt::QueuedConnection);
    button_row->addWidget(m_export_vcf_button);

    m_export_csv_button = new QPushButton(tr("Export CSV"), this);
    m_export_csv_button->setToolTip(tr("Export all contacts as a CSV spreadsheet"));
    m_export_csv_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_export_csv_button,
            &QPushButton::clicked,
            this,
            &EmailContactsDialog::onExportCsvClicked,
            Qt::QueuedConnection);
    button_row->addWidget(m_export_csv_button);

    button_row->addStretch();

    m_status_label = new QLabel(this);
    m_status_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    button_row->addWidget(m_status_label);
    m_read_strip = new BusyStrip(this);
    connect(m_read_strip, &BusyStrip::stopRequested, this, [this] {
        if (m_controller != nullptr) {
            m_controller->stopFolderRead();
        }
    });
    button_row->addWidget(m_read_strip, 1);

    button_row->addStretch();

    m_close_button = new QPushButton(tr("Close"), this);
    m_close_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_close_button, &QPushButton::clicked, this, &QDialog::accept);
    button_row->addWidget(m_close_button);

    layout->addLayout(button_row);
}

void EmailContactsDialog::setupUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);
    layout->setSpacing(ui::kSpacingDefault);
    setupHeader(layout);
    setupContactSplitter(layout);
    setupButtonRow(layout);
}

// ============================================================================
// Data loading
// ============================================================================

void EmailContactsDialog::loadContacts() {
    if (m_folder_ids.isEmpty()) {
        m_status_label->setText(tr("No contact folders found"));
        return;
    }

    m_status_label->setText(tr("Loading contacts..."));
    m_folders_loaded = 0;
    m_truncated = false;
    m_all_contacts.clear();

    // A selected contact's record still comes through the controller's navigation.
    connect(m_controller,
            &::EmailInspectorController::itemDetailLoaded,
            this,
            &EmailContactsDialog::onDetailLoaded);
    // Surface a load/export failure instead of leaving "Loading contacts..." forever.
    connect(m_controller,
            &::EmailInspectorController::errorOccurred,
            this,
            &EmailContactsDialog::onControllerError);

    // The folders and every contact's record are read on a worker thread, so the dialog opens at
    // once and says what it is reading; the reads are the ones the panel's navigation makes (L15).
    connect(m_controller,
            &::EmailInspectorController::foldersRead,
            this,
            &EmailContactsDialog::onFoldersRead);
    connect(m_controller,
            &::EmailInspectorController::foldersReadProgress,
            this,
            [this](int done, int total) {
                m_read_strip->setText(tr("Reading contacts: %1 of %2").arg(done).arg(total));
                m_read_strip->setProgress(done, total);
            });
    m_reading = true;
    m_read_strip->start(tr("Reading the contact folders..."), tr("Stop"));
    m_controller->readFoldersWithDetails({
        .folder_ids = m_folder_ids,
        .per_folder_limit = kMaxContactsPerFolder,
        .detail_types = {EmailItemType::Contact, EmailItemType::DistList},
        .max_details = kMaxTotalContacts,
    });
}

void EmailContactsDialog::onFoldersRead(const EmailFolderReadResult& result) {
    if (!m_reading) {
        return;  // Another view's read.
    }
    m_reading = false;
    if (!result.error.isEmpty()) {
        m_read_strip->fail(tr("Could not read the contacts"));
        onControllerError(result.error);
        return;
    }
    m_prefetched_details = result.details;
    if (result.stopped) {
        // Stopped part way: what was read is shown as a whole, as if those were all the folders.
        m_folders_loaded = static_cast<int>(m_folder_ids.size() - result.pages.size());
    }
    for (const EmailFolderReadPage& page : result.pages) {
        onItemsLoaded(page.folder_id, page.items, page.total);
    }
    m_prefetched_details.clear();
    m_read_strip->finish(result.stopped ? tr("Stopped: only the contacts read so far are shown.")
                                        : QString());
}

// ============================================================================
// Slots
// ============================================================================

void EmailContactsDialog::onSearchTextChanged(const QString& text) {
    m_pending_search_text = text;
    m_search_timer->start();
}

void EmailContactsDialog::onContactSelected(int row, int /*column*/) {
    if (row < 0 || row >= m_contact_table->rowCount()) {
        return;
    }
    const auto* hidden_item = m_contact_table->item(row, 0);
    if (hidden_item == nullptr) {
        return;
    }
    bool ok = false;
    const uint64_t node_id = hidden_item->data(Qt::UserRole).toULongLong(&ok);
    if (!ok) {
        return;
    }
    m_controller->loadItemDetail(node_id);
}

void EmailContactsDialog::onExportVcfClicked() {
    const QString dir_path =
        QFileDialog::getExistingDirectory(this, tr("Select Export Directory for VCF Files"));
    if (dir_path.isEmpty()) {
        return;
    }
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Vcf;
    config.output_path = dir_path;
    // One export pass aggregating every folder: the controller rejects a second
    // export while the first is still running, so a per-folder loop exported only
    // the first folder.
    config.folder_ids = m_folder_ids;
    m_controller->exportItems(config);
}

void EmailContactsDialog::onExportCsvClicked() {
    // The exporter treats output_path as a directory (it appends its own
    // contacts_export.csv), so ask for a directory, not a file name.
    const QString dir_path =
        QFileDialog::getExistingDirectory(this, tr("Select Export Directory for Contacts CSV"));
    if (dir_path.isEmpty()) {
        return;
    }
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::CsvContacts;
    config.output_path = dir_path;
    config.folder_ids = m_folder_ids;
    m_controller->exportItems(config);
}

void EmailContactsDialog::onItemsLoaded(uint64_t /*folder_id*/,
                                        QVector<sak::PstItemSummary> items,
                                        int total) {
    // A folder reporting more items than it returned was capped at the per-folder
    // limit; record that so the subset is never presented as the complete set.
    if (total > items.size()) {
        m_truncated = true;
    }
    for (const auto& item : items) {
        if (item.item_type == EmailItemType::Contact || item.item_type == EmailItemType::DistList) {
            if (m_all_contacts.size() >= kMaxTotalContacts) {
                m_truncated = true;
                break;
            }
            m_all_contacts.append(item);
        }
    }
    ++m_folders_loaded;
    if (m_folders_loaded >= m_folder_ids.size()) {
        loadContactDetails();
        filterContacts(m_search_edit->text());
        QString status = countOf(m_all_contacts.size(), tr("contact"), tr("contacts"));
        if (m_truncated) {
            status += QLatin1Char(' ');
            status += tr("(list truncated to bound memory)");
        }
        m_status_label->setText(status);
    }
}

void EmailContactsDialog::loadContactDetails() {
    // The records were read with the folders, on the worker thread (readFoldersWithDetails).
    m_loading_contact_details = true;
    for (const auto& contact : m_all_contacts) {
        if (const auto read = m_prefetched_details.constFind(contact.node_id);
            read != m_prefetched_details.cend()) {
            onDetailLoaded(*read);
        }
    }
    m_loading_contact_details = false;
}

void EmailContactsDialog::onDetailLoaded(const sak::PstItemDetail& detail) {
    if (detail.item_type != EmailItemType::Contact && detail.item_type != EmailItemType::DistList) {
        return;
    }
    m_contact_details.insert(detail.node_id, detail);
    if (!m_loading_contact_details) {
        displayContactDetail(detail);
    }
}

void EmailContactsDialog::onControllerError(const QString& error) {
    // Fail closed on the UI: never leave the dialog stuck on "Loading contacts...".
    m_status_label->setText(tr("Failed to load contacts: %1").arg(error));
}

// ============================================================================
// Helpers
// ============================================================================

void EmailContactsDialog::filterContacts(const QString& text) {
    m_contact_table->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_contact_table);
    m_contact_table->setSortingEnabled(false);
    m_contact_table->setRowCount(0);
    const QString filter = text.trimmed().toLower();

    // Pre-filter into indices so the table can be sized in a single call
    // instead of paying per-row `insertRow` cost.
    QVector<int> matching;
    matching.reserve(m_all_contacts.size());
    for (int idx = 0; idx < m_all_contacts.size(); ++idx) {
        const auto& contact = m_all_contacts.at(idx);
        if (!filter.isEmpty()) {
            const sak::PstItemDetail detail = m_contact_details.value(contact.node_id);
            const bool match = contact.subject.toLower().contains(filter) ||
                               detail.email_address.toLower().contains(filter) ||
                               detail.company_name.toLower().contains(filter);
            if (!match) {
                continue;
            }
        }
        matching.append(idx);
    }
    m_contact_table->setRowCount(static_cast<int>(matching.size()));
    for (int row = 0; row < matching.size(); ++row) {
        const auto& contact = m_all_contacts.at(matching.at(row));

        auto* name_item = new QTableWidgetItem(contact.subject);
        name_item->setData(Qt::UserRole, QVariant::fromValue(contact.node_id));
        m_contact_table->setItem(row, ColName, name_item);
        // The list's one phone column shows the first number the contact has.
        const sak::PstItemDetail detail = m_contact_details.value(contact.node_id);
        const QString phone = !detail.business_phone.isEmpty() ? detail.business_phone
                              : !detail.mobile_phone.isEmpty() ? detail.mobile_phone
                                                               : detail.home_phone;
        m_contact_table->setItem(row, ColEmail, new QTableWidgetItem(detail.email_address));
        m_contact_table->setItem(row, ColCompany, new QTableWidgetItem(detail.company_name));
        m_contact_table->setItem(row, ColPhone, new QTableWidgetItem(phone));
    }
    m_contact_table->setSortingEnabled(true);
    m_contact_table->setUpdatesEnabled(true);
}

namespace {

/// One labeled line of the detail pane, or nothing when the contact has no such value.
QString contactFieldHtml(const char* label, const QString& value) {
    if (value.isEmpty()) {
        return {};
    }
    return QStringLiteral("<p><b>%1:</b> %2</p>")
        .arg(QLatin1String(label), clampContactField(value).toHtmlEscaped());
}

QString distListMembersHtml(const sak::PstItemDetail& detail) {
    if (detail.distlist_members.isEmpty()) {
        return {};
    }
    QString html = QStringLiteral("<p><b>Members:</b></p><ul>");
    for (const auto& member : detail.distlist_members) {
        html += QStringLiteral("<li>%1 &lt;%2&gt;</li>")
                    .arg(clampContactField(member.name).toHtmlEscaped(),
                         clampContactField(member.email).toHtmlEscaped());
    }
    return html + QStringLiteral("</ul>");
}

}  // namespace

void EmailContactsDialog::displayContactDetail(const sak::PstItemDetail& detail) {
    // A distribution list has a name of its own, not a person's first and last name.
    const bool is_list = detail.item_type == EmailItemType::DistList;
    const QString heading_first = is_list ? detail.subject : detail.given_name;
    const QString heading_last = is_list ? QString() : detail.surname;
    QString html = QString::fromLatin1(ui::kHtmlContactDetailHeadingOpen)
                       .arg(ui::kHtmlDetailPaddingPx)
                       .arg(ui::htmlColor(ui::kColorTextHeading))
                       .arg(ui::kSpacingMedium)
                       .arg(clampContactField(heading_first).toHtmlEscaped())
                       .arg(clampContactField(heading_last).toHtmlEscaped());

    if (!detail.job_title.isEmpty() || !detail.company_name.isEmpty()) {
        html += QString::fromLatin1(ui::kHtmlParagraphColorMarginOpen)
                    .arg(ui::htmlColor(ui::kColorTextSecondary))
                    .arg(ui::kCssPaddingTinyPx)
                    .arg(clampContactField(detail.job_title).toHtmlEscaped());
        if (!detail.company_name.isEmpty()) {
            html += QStringLiteral(" at <b>%1</b>")
                        .arg(clampContactField(detail.company_name).toHtmlEscaped());
        }
        html += QStringLiteral("</p>");
    }

    html += QString::fromLatin1(ui::kHtmlHorizontalRule)
                .arg(ui::kCssBorderWidthDefaultPx)
                .arg(ui::htmlColor(ui::kColorBorderDefault));

    html += contactFieldHtml("Email", detail.email_address);
    html += distListMembersHtml(detail);
    html += contactFieldHtml("Business", detail.business_phone);
    html += contactFieldHtml("Mobile", detail.mobile_phone);
    html += contactFieldHtml("Home", detail.home_phone);
    // Often the full display name.
    html += contactFieldHtml("Display Name", detail.subject);

    // Notes / body
    if (!detail.body_plain.isEmpty()) {
        html += QString::fromLatin1(ui::kHtmlHorizontalRuleColorPreWrapParagraph)
                    .arg(ui::kCssBorderWidthDefaultPx)
                    .arg(ui::htmlColor(ui::kColorBorderDefault))
                    .arg(ui::htmlColor(ui::kColorTextBody))
                    .arg(clampContactField(detail.body_plain).toHtmlEscaped());
    }

    html += QStringLiteral("</div>");
    m_detail_browser->setHtml(html);
}

}  // namespace sak
