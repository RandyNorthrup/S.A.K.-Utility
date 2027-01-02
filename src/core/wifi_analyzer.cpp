// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file wifi_analyzer.cpp
/// @brief WiFi network scanning via Windows Native WiFi API

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "sak/wifi_analyzer.h"

#include "sak/layout_constants.h"
#include "sak/logger.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <memory>

#include <winsock2.h>

#include <windows.h>

#include <wlanapi.h>

#pragma comment(lib, "wlanapi.lib")

namespace sak {

namespace {
constexpr int kWlanClientVersion = 2;
constexpr int kMacAddrLen = 6;
constexpr uint32_t kFreq24GHzBase = 2'412'000;
constexpr uint32_t kFreq24GHzStep = 5000;
constexpr uint32_t kFreq24GHzCh14 = 2'484'000;
constexpr uint32_t kFreq5GHzBase = 5'000'000;
constexpr int kChannel24GHzBase = 1;
constexpr int kChannel14 = 14;
constexpr int kMaxOuiPrefixLen = 8;
constexpr int kStrongSignalRssiDbm = -50;
constexpr int kMinimumSignalRssiDbm = -100;
constexpr int kRssiToQualityScale = 2;
constexpr int kMacAddressHexWidth = 2;
constexpr int kOuiDatabaseMinimumFields = 2;
constexpr int kForcedScanDelayMs = kTimerRetryBaseMs;

void wlanFreeMemory(void* p) {
    if (p != nullptr) {
        WlanFreeMemory(p);
    }
}

template <typename T>
using WlanPtr = std::unique_ptr<T, void (*)(void*)>;

[[nodiscard]] QString ssidFromDot11Ssid(const DOT11_SSID& ssid) {
    return QString::fromUtf8(reinterpret_cast<const char*>(ssid.ucSSID),
                             static_cast<int>(ssid.uSSIDLength));
}

[[nodiscard]] int signalQualityFromRssi(int rssi_dbm) {
    if (rssi_dbm >= kStrongSignalRssiDbm) {
        return kPercentMax;
    }
    if (rssi_dbm <= kMinimumSignalRssiDbm) {
        return 0;
    }
    return kRssiToQualityScale * (rssi_dbm - kMinimumSignalRssiDbm);
}

[[nodiscard]] QString bssTypeString(DOT11_BSS_TYPE type) {
    switch (type) {
    case dot11_BSS_type_infrastructure:
        return QStringLiteral("Infrastructure");
    case dot11_BSS_type_independent:
        return QStringLiteral("Ad-hoc");
    default:
        return QStringLiteral("Unknown");
    }
}

[[nodiscard]] QString formatMacAddressString(const unsigned char* addr, int length) {
    if (addr == nullptr || length <= 0) {
        return {};
    }

    QString mac;
    for (int i = 0; i < length; ++i) {
        if (i > 0) {
            mac += QLatin1Char(':');
        }
        mac += QStringLiteral("%1")
                   .arg(addr[i], kMacAddressHexWidth, kHexBase, QLatin1Char('0'))
                   .toUpper();
    }
    return mac;
}

// -- Per-BSSID security from 802.11 information elements ----------------------
constexpr int kIeIdRsn = 48;                     ///< RSN IE (WPA2/WPA3)
constexpr int kIeIdVendor = 221;                 ///< Vendor-specific IE (holds WPA1)
constexpr uint16_t kCapabilityPrivacy = 0x0010;  ///< Beacon capability Privacy bit
constexpr int kIeHeaderLen = 2;                  ///< element id + length octets
constexpr int kSuiteLen = 4;                     ///< OUI(3) + type(1)

constexpr int kRsnVersion = 1;                   ///< the only RSN IE version defined by 802.11

constexpr unsigned int kHighByteShift = 8;  ///< high-octet shift when assembling a 16-bit LE field
constexpr int kLe16FieldBytes = 2;      ///< a 16-bit little-endian field/count occupies 2 octets
constexpr int kSuiteOuiByte2Index = 2;  ///< 3rd OUI octet within a 4-byte cipher/AKM suite
constexpr int kSuiteTypeIndex = 3;      ///< suite type octet, after the 3-octet OUI

// WPA1 vendor-specific IE selector: Microsoft OUI 00:50:F2 followed by type 0x01.
constexpr int kWpaVendorOui0 = 0x00;
constexpr int kWpaVendorOui1 = 0x50;
constexpr int kWpaVendorOui2 = 0xF2;
constexpr int kWpaVendorType = 0x01;

// SAE AKM suite selector: IEEE OUI 00:0F:AC followed by AKM type 0x08 (=> WPA3).
constexpr int kSaeAkmOui0 = 0x00;
constexpr int kSaeAkmOui1 = 0x0F;
constexpr int kSaeAkmOui2 = 0xAC;
constexpr int kSaeAkmType = 0x08;

[[nodiscard]] int readLe16(const unsigned char* p) {
    return static_cast<int>(static_cast<unsigned int>(p[0]) |
                            (static_cast<unsigned int>(p[1]) << kHighByteShift));
}

// A valid RSN IE carries at least the 2-byte Version field, and the only defined
// RSN version is 1. Reject a zero-length or garbage RSN payload so a malformed
// beacon is never labeled WPA2-secure on element-id presence alone.
[[nodiscard]] bool rsnIeIsValid(const unsigned char* d, int len) {
    return len >= kLe16FieldBytes && readLe16(d) == kRsnVersion;
}

// WPA1 vendor IE payload begins with OUI 00:50:F2 followed by type 0x01.
[[nodiscard]] bool isWpaVendorIe(const unsigned char* d, int len) {
    return len >= kSuiteLen && d[0] == kWpaVendorOui0 && d[1] == kWpaVendorOui1 &&
           d[kSuiteOuiByte2Index] == kWpaVendorOui2 && d[kSuiteTypeIndex] == kWpaVendorType;
}

// Scan an RSN IE payload for the SAE AKM suite (00:0F:AC:08) => WPA3.
[[nodiscard]] bool rsnHasSae(const unsigned char* d, int len) {
    int pos = kLe16FieldBytes + kSuiteLen;  // version(2) + group cipher suite(4)
    if (pos + kLe16FieldBytes > len) {
        return false;
    }
    const int pairwise = readLe16(d + pos);
    pos += kLe16FieldBytes + (kSuiteLen * pairwise);
    if (pos + kLe16FieldBytes > len) {
        return false;
    }
    const int akm = readLe16(d + pos);
    pos += kLe16FieldBytes;
    for (int i = 0; i < akm; ++i) {
        const int off = pos + (kSuiteLen * i);
        if (off + kSuiteLen > len) {
            break;
        }
        if (d[off] == kSaeAkmOui0 && d[off + 1] == kSaeAkmOui1 &&
            d[off + kSuiteOuiByte2Index] == kSaeAkmOui2 &&
            d[off + kSuiteTypeIndex] == kSaeAkmType) {
            return true;
        }
    }
    return false;
}

struct IeSecurityScan {
    bool rsn = false;
    bool sae = false;
    bool wpa1 = false;
};

[[nodiscard]] IeSecurityScan scanSecurityIes(const unsigned char* ie, int ie_len) {
    IeSecurityScan scan;
    if (ie == nullptr) {
        return scan;
    }
    int pos = 0;
    while (pos + kIeHeaderLen <= ie_len) {
        const int id = ie[pos];
        const int len = ie[pos + 1];
        if (pos + kIeHeaderLen + len > ie_len) {
            break;
        }
        const unsigned char* data = ie + pos + kIeHeaderLen;
        if (id == kIeIdRsn && rsnIeIsValid(data, len)) {
            scan.rsn = true;
            scan.sae = scan.sae || rsnHasSae(data, len);
        } else if (id == kIeIdVendor && isWpaVendorIe(data, len)) {
            scan.wpa1 = true;
        }
        pos += kIeHeaderLen + len;
    }
    return scan;
}

struct IeSpan {
    const unsigned char* data = nullptr;
    int len = 0;
};

// Validate the driver-reported IE blob location before parsing it. ulIeOffset must clear the fixed
// WLAN_BSS_ENTRY header and the whole [ulIeOffset, ulIeOffset+ulIeSize) span must lie inside the
// WlanGetNetworkBssList allocation (@p listBase, @p listSize bytes). A malformed offset/size --
// ultimately beacon data from a possibly-rogue AP -- yields an empty span so deriveBssSecurity
// falls back to the beacon Privacy bit instead of walking the IE parser at an out-of-bounds base.
[[nodiscard]] IeSpan validatedIeSpan(const WLAN_BSS_ENTRY& bss,
                                     const unsigned char* listBase,
                                     size_t list_size) {
    const auto* entryBase = reinterpret_cast<const unsigned char*>(&bss);
    if (entryBase < listBase) {
        return {};
    }
    const size_t entryStart = static_cast<size_t>(entryBase - listBase);
    if (list_size < entryStart || list_size - entryStart < sizeof(WLAN_BSS_ENTRY)) {
        return {};
    }
    const size_t room = list_size - entryStart;  // bytes from this entry to the allocation end
    if (bss.ulIeOffset < sizeof(WLAN_BSS_ENTRY) || bss.ulIeSize == 0 || bss.ulIeOffset > room ||
        bss.ulIeSize > room - bss.ulIeOffset) {
        return {};
    }
    return {.data = entryBase + bss.ulIeOffset, .len = static_cast<int>(bss.ulIeSize)};
}

[[nodiscard]] WiFiNetworkInfo networkFromBssEntry(const WLAN_BSS_ENTRY& bss,
                                                  const unsigned char* list_base,
                                                  size_t list_size) {
    WiFiNetworkInfo info;

    info.ssid = ssidFromDot11Ssid(bss.dot11Ssid);
    info.bssid = formatMacAddressString(bss.dot11Bssid, kMacAddrLen);

    info.rssiDbm = static_cast<int>(bss.lRssi);
    info.signalQuality = signalQualityFromRssi(info.rssiDbm);

    info.channelFrequencyKHz = bss.ulChCenterFrequency;
    info.channelNumber = WiFiAnalyzer::frequencyToChannel(info.channelFrequencyKHz);
    info.band = WiFiAnalyzer::frequencyToBand(info.channelFrequencyKHz);
    info.bssType = bssTypeString(bss.dot11BssType);

    // Authoritative per-BSSID security straight from THIS AP's beacon, so a rogue
    // AP cannot borrow a sibling BSSID's security label via a shared SSID. The IE
    // blob location is bounds-checked against the returned allocation first.
    const bool privacy = (bss.usCapabilityInformation & kCapabilityPrivacy) != 0;
    const IeSpan ie = validatedIeSpan(bss, list_base, list_size);
    const WiFiBssSecurity sec = WiFiAnalyzer::deriveBssSecurity(privacy, ie.data, ie.len);
    info.authentication = sec.authentication;
    info.encryption = sec.encryption;
    info.isSecure = sec.isSecure;

    info.apVendor = WiFiAnalyzer::lookupVendor(info.bssid);
    return info;
}

void appendBssNetworks(const WLAN_BSS_LIST& bss_list, QVector<WiFiNetworkInfo>& networks) {
    const auto* list_base = reinterpret_cast<const unsigned char*>(&bss_list);
    const size_t list_size = bss_list.dwTotalSize;
    for (DWORD j = 0; j < bss_list.dwNumberOfItems; ++j) {
        const auto& bss = bss_list.wlanBssEntries[j];
        networks.append(networkFromBssEntry(bss, list_base, list_size));
    }
}

struct AuthEntry {
    DOT11_AUTH_ALGORITHM algo{DOT11_AUTH_ALGO_80211_OPEN};
    const char* label{};
};

static constexpr AuthEntry kAuthTable[] = {
    {.algo = DOT11_AUTH_ALGO_80211_OPEN, .label = "Open"},
    {.algo = DOT11_AUTH_ALGO_80211_SHARED_KEY, .label = "Shared Key"},
    {.algo = DOT11_AUTH_ALGO_WPA, .label = "WPA-Enterprise"},
    {.algo = DOT11_AUTH_ALGO_WPA_PSK, .label = "WPA-Personal"},
    {.algo = DOT11_AUTH_ALGO_RSNA, .label = "WPA2-Enterprise"},
    {.algo = DOT11_AUTH_ALGO_RSNA_PSK, .label = "WPA2-Personal"},
};

constexpr int kWpa3AuthThreshold = 9;

QString mapAuthAlgorithm(DOT11_AUTH_ALGORITHM algo) {
    for (const auto& entry : kAuthTable) {
        if (entry.algo == algo) {
            return QString::fromLatin1(entry.label);
        }
    }
    if (static_cast<int>(algo) >= kWpa3AuthThreshold) {
        return QStringLiteral("WPA3");
    }
    return QStringLiteral("Unknown");
}

struct CipherEntry {
    const char* label{};
    DOT11_CIPHER_ALGORITHM algo{};
    bool secure{};
};

static constexpr CipherEntry kCipherTable[] = {
    {.label = "None", .algo = DOT11_CIPHER_ALGO_NONE, .secure = false},
    {.label = "WEP", .algo = DOT11_CIPHER_ALGO_WEP40, .secure = true},
    {.label = "WEP", .algo = DOT11_CIPHER_ALGO_WEP104, .secure = true},
    {.label = "WEP", .algo = DOT11_CIPHER_ALGO_WEP, .secure = true},
    {.label = "TKIP", .algo = DOT11_CIPHER_ALGO_TKIP, .secure = true},
    {.label = "AES-CCMP", .algo = DOT11_CIPHER_ALGO_CCMP, .secure = true},
};

void mapCipherAlgorithm(DOT11_CIPHER_ALGORITHM algo, QString& encryption, bool& is_secure) {
    for (const auto& entry : kCipherTable) {
        if (entry.algo == algo) {
            encryption = QString::fromLatin1(entry.label);
            is_secure = entry.secure;
            return;
        }
    }
    // An unrecognized cipher must NOT be assumed secure. Fail closed with a
    // neutral label; the authoritative isSecure comes from the beacon IE and
    // applyAuthAndEncryption only adopts this label when the two classes agree.
    encryption = QStringLiteral("Unknown");
    is_secure = false;
}

void applyAuthAndEncryption(const WLAN_AVAILABLE_NETWORK& net, WiFiNetworkInfo& info) {
    // info.isSecure was already set per-BSSID from this AP's own beacon. The
    // available-network entry is an SSID-wide aggregate, so only adopt its
    // (typically richer) auth/cipher labels when the aggregate agrees with this
    // BSSID's security class -- never let it flip isSecure. Otherwise an Open
    // evil-twin sharing a secured SSID would inherit the secure label.
    QString agg_encryption;
    bool agg_secure = false;
    mapCipherAlgorithm(net.dot11DefaultCipherAlgorithm, agg_encryption, agg_secure);
    if (agg_secure != info.isSecure) {
        return;
    }
    info.authentication = mapAuthAlgorithm(net.dot11DefaultAuthAlgorithm);
    info.encryption = std::move(agg_encryption);
}

void applyAvailableNetwork(const WLAN_AVAILABLE_NETWORK& net, QVector<WiFiNetworkInfo>& networks) {
    const QString ssid = ssidFromDot11Ssid(net.dot11Ssid);
    const bool is_connected = (net.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;

    for (auto& info : networks) {
        if (info.ssid != ssid) {
            continue;
        }

        if (is_connected) {
            info.isConnected = true;
        }
        applyAuthAndEncryption(net, info);
    }
}

void applyAvailableNetworkList(const WLAN_AVAILABLE_NETWORK_LIST& net_list,
                               QVector<WiFiNetworkInfo>& networks) {
    for (DWORD k = 0; k < net_list.dwNumberOfItems; ++k) {
        applyAvailableNetwork(net_list.Network[k], networks);
    }
}

// Scan one interface. @p readOk is set true ONLY when the BSS-list read succeeds, because that
// is the sole read that POPULATES `networks` -- the available-network list only annotates entries
// the BSS read already produced and never adds new ones. Keying readOk on the BSS read means a
// failed BSS read (e.g. the radio is off, ERROR_NDIS_DOT11_POWER_STATE_INVALID) yields readOk=false
// even if the available-list read happened to succeed, so the caller surfaces an honest scan
// failure instead of a misleading empty success.
constexpr int kScanCompleteTimeoutMs = 4000;  // upper bound on waiting for a scan to finish

// Set within a triggered scan pass when the fresh scan's completion could NOT be confirmed
// (WlanScan failed, the ACM scan-complete wait timed out, or the completion notification could
// not be registered) so the BSS-list read returns the driver's possibly-stale cache. scan()
// reads it to surface the staleness instead of emitting a stale list as a fresh success.
// thread_local: the whole scan pass runs synchronously on the calling thread, so concurrent
// WiFiAnalyzer scans on different threads never clobber one another's flag.
thread_local bool t_fresh_scan_unconfirmed = false;

void CALLBACK onWlanScanNotification(PWLAN_NOTIFICATION_DATA data, PVOID context) {
    if (context == nullptr || data == nullptr) {
        return;
    }
    if (data->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM &&
        (data->NotificationCode == wlan_notification_acm_scan_complete ||
         data->NotificationCode == wlan_notification_acm_scan_fail)) {
        SetEvent(static_cast<HANDLE>(context));
    }
}

// Trigger a scan and wait (bounded) for the driver's ACM scan-complete/scan-fail
// notification instead of blindly sleeping a fixed interval -- a fixed sleep may be
// too short (the BSS list read then returns STALE cached results) or wastefully long.
// A failed WlanScan, a wait timeout, or WAIT_FAILED are logged so a subsequent stale
// cache read is surfaced; the fixed sleep is used only when the scan started but we
// could not register for the completion notification (no signal to wait on).
void triggerScanAndWait(HANDLE handle, const GUID& guid) {
    HANDLE scan_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD prev_source = 0;
    const bool registered = scan_done != nullptr &&
                            WlanRegisterNotification(handle,
                                                     WLAN_NOTIFICATION_SOURCE_ACM,
                                                     FALSE,
                                                     &onWlanScanNotification,
                                                     scan_done,
                                                     nullptr,
                                                     &prev_source) == ERROR_SUCCESS;

    bool confirmed = false;
    const DWORD scan_status = WlanScan(handle, &guid, nullptr, nullptr, nullptr);
    if (scan_status != ERROR_SUCCESS) {
        logWarning("Wi-Fi: WlanScan failed ({}); reading the driver's cached BSS list",
                   scan_status);
    } else if (registered) {
        const DWORD waited = WaitForSingleObject(scan_done, kScanCompleteTimeoutMs);
        if (waited == WAIT_OBJECT_0) {
            confirmed = true;
        } else {
            // WAIT_TIMEOUT / WAIT_FAILED: the completion never signaled, so the BSS
            // list read below may return stale cached results -- surface that.
            logWarning("Wi-Fi: scan-complete wait did not signal ({}); results may be stale",
                       waited);
        }
    } else {
        // Scan started but we could not register for the ACM completion notification;
        // give the driver a bounded moment to refresh before reading its cache.
        QThread::msleep(kForcedScanDelayMs);
    }
    // Record that this fresh scan could not be confirmed complete so scan() can surface the
    // resulting stale-cache read rather than passing it off as a fresh success.
    if (!confirmed) {
        t_fresh_scan_unconfirmed = true;
    }

    if (registered) {
        WlanRegisterNotification(
            handle, WLAN_NOTIFICATION_SOURCE_NONE, FALSE, nullptr, nullptr, nullptr, &prev_source);
    }
    if (scan_done != nullptr) {
        CloseHandle(scan_done);
    }
}

void scanInterface(HANDLE handle,
                   const WLAN_INTERFACE_INFO& if_info,
                   bool trigger_scan,
                   QVector<WiFiNetworkInfo>& networks,
                   bool& read_ok) {
    if (trigger_scan) {
        triggerScanAndWait(handle, if_info.InterfaceGuid);
    }

    read_ok = false;

    PWLAN_BSS_LIST raw_bss_list = nullptr;
    DWORD result = WlanGetNetworkBssList(
        handle, &if_info.InterfaceGuid, nullptr, dot11_BSS_type_any, FALSE, nullptr, &raw_bss_list);

    const WlanPtr<WLAN_BSS_LIST> bss_list(raw_bss_list, &wlanFreeMemory);
    if (result == ERROR_SUCCESS && bss_list != nullptr) {
        appendBssNetworks(*bss_list, networks);
        read_ok = true;
    }

    PWLAN_AVAILABLE_NETWORK_LIST raw_net_list = nullptr;
    result = WlanGetAvailableNetworkList(handle, &if_info.InterfaceGuid, 0, nullptr, &raw_net_list);
    const WlanPtr<WLAN_AVAILABLE_NETWORK_LIST> net_list(raw_net_list, &wlanFreeMemory);

    if (result == ERROR_SUCCESS && net_list != nullptr) {
        // Annotates existing (BSS-derived) networks only; never adds entries, so it
        // must NOT mark the read successful on its own -- see the function comment.
        applyAvailableNetworkList(*net_list, networks);
    }
}

// Parse the OUI text database ("AA:BB:CC<tab>Vendor") from the first candidate
// path that opens; leaves @p db untouched if none is present.
void loadOuiDatabaseFile(QHash<QString, QString>& db) {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + QStringLiteral("/resources/network/oui_database.txt"),
        appDir + QStringLiteral("/../resources/network/oui_database.txt"),
    };

    for (const auto& path : candidates) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        QTextStream in(&file);
        while (!in.atEnd()) {
            const auto line = in.readLine().trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
                continue;
            }
            const auto parts = line.split(QLatin1Char('\t'));
            if (parts.size() >= kOuiDatabaseMinimumFields) {
                db.insert(parts[0].toUpper(), parts[1]);
            }
        }
        return;
    }
}

// Minimal built-in vendor set used only when no OUI text database ships.
void seedFallbackVendors(QHash<QString, QString>& db) {
    db.insert(QStringLiteral("00:1A:2B"), QStringLiteral("Ayecom Technology"));
    db.insert(QStringLiteral("00:50:56"), QStringLiteral("VMware"));
    db.insert(QStringLiteral("00:0C:29"), QStringLiteral("VMware"));
    db.insert(QStringLiteral("B8:27:EB"), QStringLiteral("Raspberry Pi"));
    db.insert(QStringLiteral("DC:A6:32"), QStringLiteral("Raspberry Pi"));
    db.insert(QStringLiteral("00:25:00"), QStringLiteral("Apple"));
    db.insert(QStringLiteral("3C:22:FB"), QStringLiteral("Apple"));
    db.insert(QStringLiteral("AC:DE:48"), QStringLiteral("Apple"));
    db.insert(QStringLiteral("54:60:09"), QStringLiteral("Google"));
    db.insert(QStringLiteral("F4:F5:D8"), QStringLiteral("Google"));
    db.insert(QStringLiteral("30:B5:C2"), QStringLiteral("TP-Link"));
    db.insert(QStringLiteral("50:C7:BF"), QStringLiteral("TP-Link"));
    db.insert(QStringLiteral("2C:F0:5D"), QStringLiteral("Micro-Star"));
    db.insert(QStringLiteral("00:14:BF"), QStringLiteral("Linksys"));
    db.insert(QStringLiteral("C0:56:27"), QStringLiteral("Belkin"));
    db.insert(QStringLiteral("20:E5:2A"), QStringLiteral("NETGEAR"));
    db.insert(QStringLiteral("00:1F:33"), QStringLiteral("NETGEAR"));
    db.insert(QStringLiteral("F8:32:E4"), QStringLiteral("ASUSTek"));
    db.insert(QStringLiteral("04:D4:C4"), QStringLiteral("ASUSTek"));
    db.insert(QStringLiteral("00:1E:58"), QStringLiteral("D-Link"));
    db.insert(QStringLiteral("1C:7E:E5"), QStringLiteral("D-Link"));
    db.insert(QStringLiteral("E4:F0:42"), QStringLiteral("Google"));
    db.insert(QStringLiteral("3C:5A:B4"), QStringLiteral("Google"));
    db.insert(QStringLiteral("88:71:B1"), QStringLiteral("Intel"));
    db.insert(QStringLiteral("8C:EC:4B"), QStringLiteral("Dell"));
}

/// @brief Cached OUI database for vendor lookups.
///
/// The table is built once into a function-local static; C++11 guarantees the
/// initializer runs exactly once even under concurrent first calls, so parallel
/// scans can no longer race the previous hand-rolled `loaded` flag / QHash fill.
[[nodiscard]] const QHash<QString, QString>& ouiDatabase() {
    static const QHash<QString, QString> kDb = [] {
        QHash<QString, QString> table;
        loadOuiDatabaseFile(table);
        if (table.isEmpty()) {
            // No oui_database.txt shipped/readable beside the app. This is the ONLY
            // vendor data path that ships, so seed the bundled built-in set (vendor
            // display is purely cosmetic) -- but surface that the richer file DB was
            // absent instead of silently substituting it.
            logInfo("Wi-Fi: OUI text database not found; using the built-in vendor set");
            seedFallbackVendors(table);
        }
        return table;
    }();
    return kDb;
}
}  // namespace

WiFiAnalyzer::WiFiAnalyzer(QObject* parent) : QObject(parent) {
    initializeWlan();
}

WiFiAnalyzer::~WiFiAnalyzer() {
    stopContinuousScan();
    cleanupWlan();
}

bool WiFiAnalyzer::initializeWlan() {
    if (m_wlan_initialized.load()) {
        return true;
    }

    DWORD negotiated_version = 0;
    HANDLE handle = nullptr;
    const DWORD result = WlanOpenHandle(kWlanClientVersion, nullptr, &negotiated_version, &handle);

    if (result != ERROR_SUCCESS) {
        return false;
    }

    m_wlan_handle = handle;
    m_wlan_initialized.store(true);
    return true;
}

void WiFiAnalyzer::cleanupWlan() {
    if (m_wlan_handle != nullptr) {
        WlanCloseHandle(m_wlan_handle, nullptr);
        m_wlan_handle = nullptr;
        m_wlan_initialized.store(false);
    }
}

bool WiFiAnalyzer::isWiFiAvailable() const {
    return m_wlan_initialized.load();
}

void WiFiAnalyzer::scan() {
    if (!m_wlan_initialized.load()) {
        Q_EMIT errorOccurred(QStringLiteral("Wi-Fi adapter not available"));
        Q_EMIT scanComplete({});
        return;
    }

    bool scan_error = false;
    t_fresh_scan_unconfirmed = false;
    const auto networks = performWlanScan(true, scan_error);
    m_last_scan = networks;

    // Fail CLOSED: a driver/radio failure that yields NO data (e.g. the radio is off) is reported
    // honestly via errorOccurred rather than as a misleading "0 networks" success. A partial scan
    // (some interface produced data) is still a success.
    if (scan_error && networks.isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral(
            "Wi-Fi scan failed (no data from the adapter -- the radio may be off or there is no "
            "wireless interface)"));
        Q_EMIT scanComplete(networks);
        return;
    }

    // The scan returned data but its completion could not be confirmed, so the list may be the
    // driver's cached results. Surface that as an advisory WITHOUT withholding the still-useful
    // data -- scanComplete is emitted below regardless.
    if (t_fresh_scan_unconfirmed) {
        Q_EMIT errorOccurred(QStringLiteral(
            "Wi-Fi scan results may be stale: the adapter did not confirm scan completion"));
    }

    Q_EMIT scanComplete(networks);

    const auto channels = calculateChannelUtilization(networks);
    Q_EMIT channelUtilizationUpdated(channels);
}

void WiFiAnalyzer::startContinuousScan(int interval_ms) {
    if (interval_ms <= 0) {
        // Reject 0 too: a 0 ms timer fires every event-loop turn, spinning the CPU
        // and hammering the driver. A continuous scan needs a positive interval.
        sak::logWarning("WiFiAnalyzer::startContinuousScan: ignoring non-positive interval {}",
                        interval_ms);
        return;
    }
    stopContinuousScan();

    m_scan_timer = new QTimer(this);
    connect(m_scan_timer, &QTimer::timeout, this, [this] {
        // Continuous scans skip WlanScan + Sleep to avoid blocking the GUI
        if (!m_wlan_initialized.load()) {
            return;
        }
        bool scan_error =
            false;  // background refresh: a transient read error just yields no update
        const auto networks = performWlanScan(false, scan_error);
        if (scan_error && networks.isEmpty()) {
            // Transient driver/radio failure -> keep the last good scan rather than
            // clobbering it with an empty list and emitting a misleading "0 networks".
            return;
        }
        m_last_scan = networks;
        Q_EMIT scanComplete(networks);
        const auto channels = calculateChannelUtilization(networks);
        Q_EMIT channelUtilizationUpdated(channels);
    });
    m_scan_timer->start(interval_ms);
    // No initial scan here. The first scan triggers a fresh WlanScan and waits for its
    // completion notification, which must not run on the GUI thread; the caller runs it on a
    // worker first (NetworkDiagnosticController::startContinuousWiFiScan) and only then starts
    // this cached-list refresh, so the two never write m_lastScan at the same time.
}

void WiFiAnalyzer::stopContinuousScan() {
    if (m_scan_timer != nullptr) {
        m_scan_timer->stop();
        delete m_scan_timer;
        m_scan_timer = nullptr;
    }
}

QVector<WiFiNetworkInfo> WiFiAnalyzer::getLastScanResults() const {
    return m_last_scan;
}

QVector<WiFiNetworkInfo> WiFiAnalyzer::performWlanScan(bool trigger_scan, bool& scan_error) {
    scan_error = false;
    QVector<WiFiNetworkInfo> networks;

    if (m_wlan_handle == nullptr) {
        scan_error = true;
        return networks;
    }

    auto* handle = static_cast<HANDLE>(m_wlan_handle);

    PWLAN_INTERFACE_INFO_LIST raw_if_list = nullptr;
    const DWORD result = WlanEnumInterfaces(handle, nullptr, &raw_if_list);
    const WlanPtr<WLAN_INTERFACE_INFO_LIST> if_list(raw_if_list, &wlanFreeMemory);
    if (result != ERROR_SUCCESS || if_list == nullptr || if_list->dwNumberOfItems == 0) {
        scan_error = true;  // no wireless interface to scan (enum failed or zero adapters)
        return networks;
    }

    bool any_interface_ok = false;
    for (DWORD i = 0; i < if_list->dwNumberOfItems; ++i) {
        bool interface_ok = false;
        scanInterface(handle, if_list->InterfaceInfo[i], trigger_scan, networks, interface_ok);
        any_interface_ok = any_interface_ok || interface_ok;
    }
    // Every interface's list reads errored (e.g. radio off) -> the scan FAILED; distinguish that
    // from a genuine empty result (a read succeeded with zero networks).
    scan_error = !any_interface_ok;
    return networks;
}

WiFiNetworkInfo WiFiAnalyzer::getCurrentConnection() const {
    // Return the connected network from last scan
    for (const auto& net : m_last_scan) {
        if (net.isConnected) {
            return net;
        }
    }
    return {};
}

int WiFiAnalyzer::frequencyToChannel(uint32_t freq_k_hz) {
    // 2.4 GHz band: channels 1-13 (2412 MHz to 2472 MHz, 5 MHz spacing)
    if (freq_k_hz >= kFreq24GHzBase && freq_k_hz < kFreq24GHzCh14) {
        return kChannel24GHzBase + static_cast<int>((freq_k_hz - kFreq24GHzBase) / kFreq24GHzStep);
    }

    // Channel 14 (Japan only): 2484 MHz
    if (freq_k_hz == kFreq24GHzCh14) {
        return kChannel14;
    }

    // 6 GHz band (5955 MHz - 7115 MHz): channels 1, 5, 9, ... with 5 MHz spacing
    if (freq_k_hz >= netdiag::kFreq6GHzStart) {
        return 1 + static_cast<int>((freq_k_hz - netdiag::kFreq6GHzStart) / kFreq24GHzStep);
    }

    // 5 GHz band
    if (freq_k_hz >= kFreq5GHzBase) {
        return static_cast<int>((freq_k_hz - kFreq5GHzBase) / kFreq24GHzStep);
    }

    return 0;
}

QString WiFiAnalyzer::frequencyToBand(uint32_t freq_k_hz) {
    if (freq_k_hz >= netdiag::kFreq6GHzStart && freq_k_hz <= netdiag::kFreq6GHzEnd) {
        return QStringLiteral("6 GHz");
    }
    if (freq_k_hz >= netdiag::kFreq5GHzStart && freq_k_hz <= netdiag::kFreq5GHzEnd) {
        return QStringLiteral("5 GHz");
    }
    if (freq_k_hz >= netdiag::kFreq2GHzStart && freq_k_hz <= netdiag::kFreq2GHzEnd) {
        return QStringLiteral("2.4 GHz");
    }
    return QStringLiteral("Unknown");
}

QString WiFiAnalyzer::lookupVendor(const QString& bssid) {
    if (bssid.length() < kMaxOuiPrefixLen) {
        return {};
    }

    // OUI is first 3 octets: "AA:BB:CC"
    const QString prefix = bssid.left(kMaxOuiPrefixLen).toUpper();
    const auto& db = ouiDatabase();
    const auto it = db.find(prefix);
    if (it != db.end()) {
        return it.value();
    }
    return {};
}

WiFiBssSecurity WiFiAnalyzer::deriveBssSecurity(bool privacy_bit,
                                                const unsigned char* ie,
                                                int ie_len) {
    WiFiBssSecurity sec;
    const IeSecurityScan ie_scan = scanSecurityIes(ie, ie_len);
    if (ie_scan.rsn) {
        sec.authentication = ie_scan.sae ? QStringLiteral("WPA3") : QStringLiteral("WPA2");
        sec.encryption = QStringLiteral("AES-CCMP");
        sec.isSecure = true;
        return sec;
    }
    if (ie_scan.wpa1) {
        sec.authentication = QStringLiteral("WPA");
        sec.encryption = QStringLiteral("TKIP");
        sec.isSecure = true;
        return sec;
    }
    if (privacy_bit) {
        // Privacy bit set but no RSN/WPA IE => legacy WEP (encrypted, but weak).
        sec.authentication = QStringLiteral("WEP");
        sec.encryption = QStringLiteral("WEP");
        sec.isSecure = true;
        return sec;
    }
    sec.authentication = QStringLiteral("Open");
    sec.encryption = QStringLiteral("None");
    sec.isSecure = false;
    return sec;
}

QVector<WiFiChannelUtilization> WiFiAnalyzer::calculateChannelUtilization(
    const QVector<WiFiNetworkInfo>& networks) {
    // Key by band+channel: 2.4/5/6 GHz reuse channel numbers (e.g. 6 GHz ch 1 vs 2.4 GHz ch 1),
    // so a channel-only key merges different bands into one bogus entry. frequencyToBand only
    // returns "2.4 GHz"/"5 GHz"/"6 GHz"/"Unknown", none containing '|', so the delimiter is safe.
    QHash<QString, WiFiChannelUtilization> channelMap;

    for (const auto& net : networks) {
        if (net.channelNumber <= 0) {
            continue;
        }

        const QString key = net.band + QLatin1Char('|') + QString::number(net.channelNumber);
        auto& util = channelMap[key];
        util.channelNumber = net.channelNumber;
        util.band = net.band;
        util.networkCount++;
        util.ssids.append(net.ssid);
        util.averageSignalDbm += static_cast<double>(net.rssiDbm);
    }

    QVector<WiFiChannelUtilization> result;
    result.reserve(channelMap.size());

    for (auto it = channelMap.begin(); it != channelMap.end(); ++it) {
        auto& util = it.value();
        if (util.networkCount > 0) {
            util.averageSignalDbm /= static_cast<double>(util.networkCount);
        }
        // Interference score: number of networks * signal strength factor
        // Clamp to zero so very weak signals don't produce negative scores
        util.interferenceScore =
            static_cast<double>(util.networkCount) *
            std::max(0.0,
                     1.0 - (util.averageSignalDbm / static_cast<double>(netdiag::kSignalWeak)));
        result.append(util);
    }

    // Sort by channel number, then band so entries sharing a channel across bands are deterministic
    std::ranges::sort(result,

                      [](const WiFiChannelUtilization& a, const WiFiChannelUtilization& b) {
                          if (a.channelNumber != b.channelNumber) {
                              return a.channelNumber < b.channelNumber;
                          }
                          return a.band < b.band;
                      });

    return result;
}

QString WiFiAnalyzer::formatMacAddress(const unsigned char* addr, int length) {
    return formatMacAddressString(addr, length);
}

}  // namespace sak
