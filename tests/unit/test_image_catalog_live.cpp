// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_image_catalog_live.cpp
/// @brief The download library against the real vendors. Network, so never in T2:
///
///  - freshnessOfEveryImage_Network (the nightly, tooling-extended: test_image_catalog_freshness):
///    every entry's listing read, its newest release found, its checksum and signature proved,
///    every mirror asked for the image's first byte, each release line watched. It FAILS when a
///    listing cannot be read or no longer matches (a renamed or dead vendor URL, a changed
///    format), when a checksum or signature does not verify, or when every mirror of an image is
///    dead. It FLAGS (in the report, without failing) a pin behind the vendor's latest, a single
///    dead mirror, a newer release line, and a signing key that expires within 90 days. The report
///    is image_catalog_freshness.md and .json in the test's output folder.
///  - downloadEveryImage_Network (manual, on a test PC only:
///  scripts/run_image_catalog_live_suite.ps1):
///    every entry downloaded through the app's own pipeline and bundled aria2c, verified, and
///    recorded; one mirror down is tolerated by the pipeline's own failover, and the run fails
///    only for an image no mirror could deliver.

#include "sak/image_catalog.h"
#include "sak/image_download_pipeline.h"
#include "sak/image_release_resolver.h"
#include "sak/network_transfer_runner.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QThread>
#include <QtTest/QtTest>

using namespace sak::image_catalog;

namespace {

constexpr int kKeyExpiryWarningDays = 90;
constexpr int kProbeTimeoutMs = 30'000;

const Catalog& catalog() {
    static const Catalog loaded = [] {
        auto parsed = loadBuiltInCatalog();
        if (!parsed) {
            qFatal("catalog: %s", qPrintable(parsed.error()));
        }
        return *parsed;
    }();
    return loaded;
}

/// Does @p url answer for the image? Asks for the first byte and stops at the headers.
QString probe(const QString& url) {
    sak::NetworkTransferRequest request;
    request.url = QUrl(url);
    request.raw_headers = {{"User-Agent", "SAK-Utility/1.0"}, {"Range", "bytes=0-0"}};
    request.timeout_ms = kProbeTimeoutMs;
    request.max_response_bytes = 1024;
    request.on_size_declared = [](qint64) {
        return QStringLiteral("answered");
    };
    const auto result = sak::runNetworkTransfer(request);
    const bool answered = result.http_status == 200 || result.http_status == 206;
    return answered
               ? QString()
               : QStringLiteral("%1 (HTTP %2)").arg(result.error_message).arg(result.http_status);
}

QStringList expiringKeys(const Entry& entry, const QMap<QString, QString>& vars) {
    QStringList warnings;
    for (const QString& id_template : entry.signature.keys) {
        const QString id = expandTemplate(id_template, vars).value_or(id_template);
        for (const auto& certificate : catalog().keys.value(id).certificates) {
            const QDateTime expires = certificate.primary.expires;
            if (expires.isValid() &&
                QDateTime::currentDateTimeUtc().daysTo(expires) < kKeyExpiryWarningDays) {
                warnings.append(
                    QStringLiteral("key %1 expires %2").arg(id, expires.toString(Qt::ISODate)));
            }
        }
    }
    return warnings;
}

struct Freshness {
    QJsonObject row;
    QStringList failures;
    QStringList flags;
};

/// The mirrors of @p urls that do not answer for the image, each with why.
QStringList deadMirrors(const QStringList& urls) {
    QStringList dead;
    for (const QString& url : urls) {
        if (const QString problem = probe(url); !problem.isEmpty()) {
            dead.append(QStringLiteral("%1: %2").arg(url, problem));
        }
    }
    return dead;
}

Freshness checkEntry(const Entry& entry) {
    Freshness out;
    out.row.insert("id", entry.id);
    out.row.insert("pinned", entry.pinned_version);
    ReleaseResolver resolver(catalog(), networkFetcher({}));
    const auto release = resolver.resolve(entry);
    if (!release) {
        out.failures.append(QStringLiteral("%1: %2").arg(entry.id, release.error()));
        out.row.insert("error", release.error());
        return out;
    }
    out.row.insert("version", release->version);
    out.row.insert("date", release->date.toString(Qt::ISODate));
    out.row.insert("integrity", release->integrity);
    if (release->source == ReleaseSource::PinnedFallback) {
        out.failures.append(QStringLiteral("%1: the listing could not be read (%2)")
                                .arg(entry.id, release->fallback_reason));
    }
    if (!entry.rolling_file && compareVersions(entry.pinned_version, release->version) < 0) {
        out.flags.append(QStringLiteral("%1: pinned %2 is behind the vendor's %3")
                             .arg(entry.id, entry.pinned_version, release->version));
    }
    const QStringList dead = deadMirrors(release->download_urls);
    if (dead.size() == release->download_urls.size()) {
        out.failures.append(
            QStringLiteral("%1: every mirror is dead: %2").arg(entry.id, dead.join("; ")));
    } else if (!dead.isEmpty()) {
        out.flags.append(QStringLiteral("%1: mirror down: %2").arg(entry.id, dead.join("; ")));
    }
    if (entry.line_watch && probe(entry.line_watch->url).isEmpty()) {
        out.flags.append(QStringLiteral("%1: %2").arg(entry.id, entry.line_watch->means));
    }
    out.flags.append(expiringKeys(entry, release->vars));
    out.row.insert("dead_mirrors", QJsonArray::fromStringList(dead));
    return out;
}

void writeReport(const QString& base,
                 const QJsonArray& rows,
                 const QStringList& failures,
                 const QStringList& flags) {
    QJsonObject report{{"checked", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                       {"entries", rows},
                       {"failures", QJsonArray::fromStringList(failures)},
                       {"flags", QJsonArray::fromStringList(flags)}};
    QFile json(base + ".json");
    if (json.open(QIODevice::WriteOnly)) {
        json.write(QJsonDocument(report).toJson());
    }
    QFile md(base + ".md");
    if (md.open(QIODevice::WriteOnly)) {
        QTextStream out(&md);
        out << "# Download library freshness, " << report.value("checked").toString() << "\n\n";
        out << "| Image | Pinned | Latest | Date | Integrity |\n|---|---|---|---|---|\n";
        for (const QJsonValue& value : rows) {
            const QJsonObject row = value.toObject();
            out << "| " << row.value("id").toString() << " | " << row.value("pinned").toString()
                << " | " << row.value("version").toString(row.value("error").toString()) << " | "
                << row.value("date").toString() << " | " << row.value("integrity").toString()
                << " |\n";
        }
        out << "\n## Failures\n\n";
        for (const QString& failure : failures) {
            out << "- " << failure << "\n";
        }
        out << "\n## Flags\n\n";
        for (const QString& flag : flags) {
            out << "- " << flag << "\n";
        }
    }
}

QString sha256Of(const QString& path);

/// One entry through the product's resolver and pipeline: the record of what happened.
QJsonObject downloadOne(const Entry& entry,
                        const QString& root,
                        const QString& aria2c,
                        bool keep,
                        QStringList& failures) {
    QJsonObject row{{"id", entry.id}};
    ReleaseResolver resolver(catalog(), networkFetcher({}));
    const auto release = resolver.resolve(entry);
    if (!release) {
        failures.append(entry.id + ": " + release.error());
        row.insert("error", release.error());
        return row;
    }
    PipelineCallbacks callbacks;
    callbacks.status = [](PipelineStage, const QString& text) {
        qInfo().noquote() << text;
    };
    // SAK-ALLOW-BLOCKING: the live suite's own backoff, on the test's thread.
    callbacks.wait = [](int ms) {
        QThread::msleep(static_cast<unsigned long>(ms));
    };
    const QString destination = QDir(root).filePath("images/" + savedFileName(*release));
    QFile::remove(destination);
    const auto image = runImageDownload(
        {&catalog(), *release, QDir(root).filePath("work-" + entry.id), destination},
        aria2cTransfer(aria2c),
        callbacks);
    row.insert("version", release->version);
    row.insert("source", release->source == ReleaseSource::Latest ? "latest" : "other");
    row.insert("integrity", release->integrity);
    if (!image) {
        failures.append(entry.id + ": " + image.error());
        row.insert("error", image.error());
        return row;
    }
    row.insert("file", QDir::toNativeSeparators(image->path));
    row.insert("bytes", QString::number(image->size));
    row.insert("sha256", sha256Of(image->path));
    row.insert("served_by", image->served_by);
    row.insert("passed_over", QJsonArray::fromStringList(image->passed_over));
    if (!keep) {
        QFile::remove(image->path);
    }
    return row;
}

QString sha256Of(const QString& path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
        return {};
    }
    return QString::fromLatin1(hash.result().toHex());
}

}  // namespace

class TestImageCatalogLive : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void freshnessOfEveryImage_Network();
    void downloadEveryImage_Network();
};

void TestImageCatalogLive::freshnessOfEveryImage_Network() {
    if (qEnvironmentVariable("SAK_RUN_IMAGE_CATALOG_FRESHNESS") != QLatin1String("1")) {
        QSKIP(
            "Set SAK_RUN_IMAGE_CATALOG_FRESHNESS=1 to check every vendor live (the nightly does)");
    }
    QJsonArray rows;
    QStringList failures;
    QStringList flags;
    for (const Entry& entry : catalog().entries) {
        const Freshness checked = checkEntry(entry);
        rows.append(checked.row);
        failures.append(checked.failures);
        flags.append(checked.flags);
        qInfo().noquote() << entry.id << checked.row.value("version").toString()
                          << checked.row.value("date").toString();
    }
    writeReport(QDir::current().filePath("image_catalog_freshness"), rows, failures, flags);
    for (const QString& flag : std::as_const(flags)) {
        qInfo().noquote() << "FLAG:" << flag;
    }
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join('\n')));
}

void TestImageCatalogLive::downloadEveryImage_Network() {
    if (qEnvironmentVariable("SAK_RUN_LIVE_IMAGE_DOWNLOADS") != QLatin1String("1")) {
        QSKIP("Set SAK_RUN_LIVE_IMAGE_DOWNLOADS=1 and SAK_LIVE_DOWNLOAD_DIR on a test PC");
    }
    const QString root = qEnvironmentVariable("SAK_LIVE_DOWNLOAD_DIR");
    QVERIFY2(!root.isEmpty() && QDir(root).exists(), "SAK_LIVE_DOWNLOAD_DIR must name a folder");
    const QStringList only =
        qEnvironmentVariable("SAK_LIVE_DOWNLOAD_ONLY").split(',', Qt::SkipEmptyParts);
    const bool keep = qEnvironmentVariable("SAK_LIVE_DOWNLOAD_KEEP") == QLatin1String("1");
    const QString aria2c =
        QDir(QCoreApplication::applicationDirPath()).filePath("tools/uup/aria2c.exe");
    QVERIFY2(QFile::exists(aria2c), qPrintable(aria2c));
    QJsonArray rows;
    QStringList failures;
    for (const Entry& entry : catalog().entries) {
        if (only.isEmpty() || only.contains(entry.id)) {
            rows.append(downloadOne(entry, root, aria2c, keep, failures));
        }
    }
    QFile results(
        QDir(root).filePath(QStringLiteral("results-%1.json")
                                .arg(QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss"))));
    if (results.open(QIODevice::WriteOnly)) {
        results.write(QJsonDocument(QJsonObject{{"entries", rows},
                                                {"failures", QJsonArray::fromStringList(failures)}})
                          .toJson());
    }
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join('\n')));
}

QTEST_GUILESS_MAIN(TestImageCatalogLive)
#include "test_image_catalog_live.moc"
