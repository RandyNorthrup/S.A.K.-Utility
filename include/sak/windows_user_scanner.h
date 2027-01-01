// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/user_profile_types.h"

#include <QObject>

#include <functional>

namespace sak {

/// What a user scan run on a worker thread hands back to the page that started it.
struct UserScanResult {
    QVector<UserProfile> users;
    /// False when the accounts could not be read (or the scan was stopped).
    bool query_ok{false};
};

/**
 * @brief Scans Windows system for user profiles
 *
 * Uses Windows NetUserEnum API to enumerate local user accounts
 * and validates their profile directories exist.
 */
class WindowsUserScanner : public QObject {
    Q_OBJECT

public:
    explicit WindowsUserScanner(QObject* parent = nullptr);

    /**
     * @brief Scan the system for local Windows user profiles (NetUserEnum normal SAM accounts).
     *        Cached domain/Entra-only accounts and orphaned profiles without a local account are
     *        NOT enumerated, so a genuine local result is not a claim of every profile on disk.
     * @return List of detected user profiles
     */
    QVector<UserProfile> scanUsers();

    /**
     * @brief Scan the system for local Windows user profiles (NetUserEnum normal SAM accounts),
     *        reporting whether the enumeration succeeded
     * @param queryOk Set false if the underlying NetUserEnum call failed (e.g. access denied
     *                without elevation); true for a genuine result (including a genuine empty
     *                one). Lets a caller tell "no users" from "could not read users".
     * @return List of detected user profiles
     */
    QVector<UserProfile> scanUsers(bool& queryOk);

    /// @brief The same accounts scanUsers() finds, with their profile path and SID, but without
    ///        sizing any folder (total_size_estimated 0, no folder selections). For a caller that
    ///        only needs the accounts, such as the restore wizard's destination list: sizing walks
    ///        every profile.
    QVector<UserProfile> scanUserAccounts(bool& query_ok);

    /// @brief A check the scan polls before each account and between the files of each folder it
    ///        sizes; once it returns true the scan stops, returns no profiles and reports
    ///        queryOk false. Set it before scanning on the thread that scans.
    void setCancelCheck(std::function<bool()> cancelled);

    /**
     * @brief Get current logged-in username
     */
    static QString getCurrentUsername();

    /**
     * @brief Get user's SID from username
     * @param username Windows username
     * @return SID string (S-1-5-21-...) or empty if failed
     */
    static QString getUserSID(const QString& username);

    /**
     * @brief Get profile path for username
     * @param username Windows username
     * @return Profile path (C:\Users\Username) or empty if not found
     */
    static QString getProfilePath(const QString& username);

    // No session-state accessor here: isUserLoggedIn() was removed with its WTS dependency
    // because nothing in the product ever asked whether a profile's owner was signed in.

    /**
     * @brief Estimate size of user profile
     * @param profile_path Path to user profile
     * @return Estimated size in bytes (quick estimate, not full scan)
     */
    static qint64 estimateProfileSize(const QString& profile_path,
                                      const std::function<bool()>& cancelled = {});

    /// @brief Sum of file sizes directly under @p folder_path (recursive), capped
    ///        at @p file_limit files. Unlike estimateProfileSize (which expects a
    ///        profile ROOT and scans its standard subfolders), this sizes a single
    ///        folder -- so a per-folder selection reports a real size, not 0. NOTE:
    ///        the walk stops after @p file_limit files, so a folder with more files
    ///        than that reports a LOWER-BOUND size, not the exact total.
    ///        Unit-testable.
    [[nodiscard]] static qint64 sumFolderFileSizes(const QString& folder_path,
                                                   int file_limit,
                                                   const std::function<bool()>& cancelled = {});

    /**
     * @brief Get default folder selections for a user
     * @param profile_path User profile path
     * @return Standard folder selections with basic info
     */
    static QVector<FolderSelection> getDefaultFolderSelections(
        const QString& profile_path, const std::function<bool()>& cancelled = {});

Q_SIGNALS:
    void scanProgress(int current, int total);
    void userFound(const QString& username);

private:
    bool enumerateWindowsUsers(QVector<UserProfile>& profiles, bool with_sizes);
    [[nodiscard]] bool cancelRequested() const;
    void sizeProfile(UserProfile& profile) const;
    /// Fills @p profile for the account @p name; false when it has no profile folder here.
    static bool readAccount(const wchar_t* name,
                            const QString& current_user_lower,
                            UserProfile& profile);

    std::function<bool()> m_cancelled;
};

}  // namespace sak
