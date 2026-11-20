// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file error_codes.h
/// @brief Error code definitions for SAK Utility
/// @note Using std::expected pattern for type-safe error handling
/// @note All error codes form part of the stable API surface. Codes not yet
///       used in production are reserved for planned features (memory
///       diagnostics, etc.) and must not be removed or renumbered.

#pragma once

#include <algorithm>
#include <string_view>
#include <system_error>

namespace sak {

/// @brief General error codes for file system operations
enum class error_code {
    success = 0,

    // File system errors (1-99)
    file_not_found = 1,
    permission_denied = 2,
    path_too_long = 3,
    invalid_path = 4,
    disk_full = 5,
    file_already_exists = 6,
    directory_not_empty = 7,
    is_directory = 8,
    not_a_directory = 9,
    file_too_large = 10,
    invalid_filename = 11,
    circular_reference = 12,
    symlink_loop = 13,

    // I/O errors (100-199)
    read_error = 100,
    write_error = 101,
    seek_error = 102,
    truncate_error = 103,
    flush_error = 104,
    lock_error = 105,
    invalid_argument = 106,

    // Hash/verification errors (200-299)
    hash_calculation_failed = 200,
    hash_mismatch = 201,
    verification_failed = 202,
    corrupted_data = 203,

    // Configuration errors (300-399)
    invalid_configuration = 300,
    missing_required_field = 301,
    parse_error = 302,
    unsupported_version = 303,

    // Platform errors (400-499)
    platform_not_supported = 400,
    permission_update_failed = 401,
    registry_access_denied = 402,
    plist_parse_error = 403,
    elevation_required = 404,
    elevation_failed = 405,
    environment_error = 406,
    execution_failed = 407,
    not_found = 408,
    elevation_denied = 409,
    elevation_timeout = 410,
    helper_connection_failed = 411,
    helper_crashed = 412,
    task_not_allowed = 413,
    privilege_failed = 414,
    untrusted_program_file = 415,
    program_check_failed = 416,

    // Threading errors (500-599)
    thread_creation_failed = 500,
    operation_cancelled = 501,
    timeout = 502,
    deadlock_detected = 503,

    // Memory errors (600-699)
    out_of_memory = 600,
    allocation_failed = 601,
    buffer_overflow = 602,

    // Scanner/organizer errors (700-799)
    scan_failed = 700,
    organization_failed = 701,
    duplicate_resolution_failed = 702,
    license_scan_failed = 703,
    backup_failed = 704,

    // Network errors (800-899)
    network_unavailable = 800,
    connection_failed = 801,
    transfer_failed = 802,
    network_timeout = 803,
    protocol_error = 804,
    authentication_failed = 805,

    // Security/validation errors (850-899)
    validation_failed = 850,
    path_traversal_attempt = 851,
    invalid_file = 852,
    integer_overflow = 853,
    insufficient_disk_space = 854,
    insufficient_memory = 855,
    resource_limit_reached = 856,
    filesystem_error = 857,
    crypto_error = 858,
    decrypt_failed = 859,
    invalid_format = 860,

    // Generic errors (900-999)
    unknown_error = 900,
    not_implemented = 901,
    internal_error = 902,
    assertion_failed = 903,
    invalid_operation = 904,
    partial_failure = 905,

    // Email / PST parser errors (1000-1099)
    pst_invalid_header = 1000,
    pst_unsupported_encryption = 1001,
    pst_corrupted_btree = 1002,
    pst_node_not_found = 1003,
    pst_block_not_found = 1004,
    pst_invalid_heap = 1005,
    pst_property_context_error = 1006,
    pst_table_context_error = 1007,
    pst_folder_traversal_error = 1008,
    pst_item_read_error = 1009,
    pst_attachment_error = 1010,
    pst_decompression_failed = 1018,
    pst_integrity_check_failed = 1019,
    mbox_invalid_format = 1011,
    mbox_message_parse_error = 1012,
    email_search_failed = 1013,
    email_export_failed = 1014,
    email_profile_discovery_failed = 1015,
    email_backup_failed = 1016,
    email_restore_failed = 1017,
};

struct ErrorCodeMessage {
    error_code code{};
    std::string_view text;
};

inline constexpr ErrorCodeMessage kErrorCodeMessages[] = {
    {.code = error_code::success, .text = "Success"},
    {.code = error_code::file_not_found, .text = "File not found"},
    {.code = error_code::permission_denied, .text = "Permission denied"},
    {.code = error_code::path_too_long, .text = "Path too long"},
    {.code = error_code::invalid_path, .text = "Invalid path"},
    {.code = error_code::disk_full, .text = "Disk full"},
    {.code = error_code::file_already_exists, .text = "File already exists"},
    {.code = error_code::directory_not_empty, .text = "Directory not empty"},
    {.code = error_code::is_directory, .text = "Path is a directory"},
    {.code = error_code::not_a_directory, .text = "Path is not a directory"},
    {.code = error_code::file_too_large, .text = "File too large"},
    {.code = error_code::invalid_filename, .text = "Invalid filename"},
    {.code = error_code::circular_reference, .text = "Circular reference detected"},
    {.code = error_code::symlink_loop, .text = "Symlink loop detected"},
    {.code = error_code::read_error, .text = "Read error"},
    {.code = error_code::write_error, .text = "Write error"},
    {.code = error_code::seek_error, .text = "Seek error"},
    {.code = error_code::truncate_error, .text = "Truncate error"},
    {.code = error_code::flush_error, .text = "Flush error"},
    {.code = error_code::lock_error, .text = "Lock error"},
    {.code = error_code::invalid_argument, .text = "Invalid argument"},
    {.code = error_code::hash_calculation_failed, .text = "Hash calculation failed"},
    {.code = error_code::hash_mismatch, .text = "Hash mismatch"},
    {.code = error_code::verification_failed, .text = "Verification failed"},
    {.code = error_code::corrupted_data, .text = "Corrupted data"},
    {.code = error_code::invalid_configuration, .text = "Invalid configuration"},
    {.code = error_code::missing_required_field, .text = "Missing required field"},
    {.code = error_code::parse_error, .text = "Parse error"},
    {.code = error_code::unsupported_version, .text = "Unsupported version"},
    {.code = error_code::platform_not_supported, .text = "Platform not supported"},
    {.code = error_code::permission_update_failed, .text = "Permission update failed"},
    {.code = error_code::registry_access_denied, .text = "Registry access denied"},
    {.code = error_code::plist_parse_error, .text = "Plist parse error"},
    {.code = error_code::elevation_required, .text = "Elevation required"},
    {.code = error_code::elevation_failed, .text = "Elevation failed"},
    {.code = error_code::environment_error, .text = "Environment error"},
    {.code = error_code::execution_failed, .text = "Execution failed"},
    {.code = error_code::not_found, .text = "Not found"},
    {.code = error_code::elevation_denied, .text = "User cancelled elevation request"},
    {.code = error_code::elevation_timeout, .text = "Elevated helper did not respond in time"},
    {.code = error_code::helper_connection_failed, .text = "Could not connect to elevated helper"},
    {
        .code = error_code::untrusted_program_file,
        .text =
            "A file in S.A.K.'s folder is not part of S.A.K., so it will not run as administrator",
    },
    {
        .code = error_code::program_check_failed,
        .text = "S.A.K. could not check its own program files, so it will not run as administrator",
    },
    {.code = error_code::helper_crashed, .text = "Elevated helper exited unexpectedly"},
    {.code = error_code::task_not_allowed, .text = "Task not in elevated helper allowlist"},
    {.code = error_code::privilege_failed, .text = "Failed to enable required privilege"},
    {.code = error_code::thread_creation_failed, .text = "Thread creation failed"},
    {.code = error_code::operation_cancelled, .text = "Operation cancelled"},
    {.code = error_code::timeout, .text = "Operation timed out"},
    {.code = error_code::deadlock_detected, .text = "Deadlock detected"},
    {.code = error_code::out_of_memory, .text = "Out of memory"},
    {.code = error_code::allocation_failed, .text = "Allocation failed"},
    {.code = error_code::buffer_overflow, .text = "Buffer overflow"},
    {.code = error_code::scan_failed, .text = "Scan failed"},
    {.code = error_code::organization_failed, .text = "Organization failed"},
    {.code = error_code::duplicate_resolution_failed, .text = "Duplicate resolution failed"},
    {.code = error_code::license_scan_failed, .text = "License scan failed"},
    {.code = error_code::backup_failed, .text = "Backup failed"},
    {.code = error_code::network_unavailable, .text = "Network unavailable"},
    {.code = error_code::connection_failed, .text = "Connection failed"},
    {.code = error_code::transfer_failed, .text = "Transfer failed"},
    {.code = error_code::network_timeout, .text = "Network timeout"},
    {.code = error_code::protocol_error, .text = "Protocol error"},
    {.code = error_code::authentication_failed, .text = "Authentication failed"},
    {.code = error_code::validation_failed, .text = "Validation failed"},
    {.code = error_code::path_traversal_attempt, .text = "Path traversal attempt detected"},
    {.code = error_code::invalid_file, .text = "Invalid file"},
    {.code = error_code::integer_overflow, .text = "Integer overflow"},
    {.code = error_code::insufficient_disk_space, .text = "Insufficient disk space"},
    {.code = error_code::insufficient_memory, .text = "Insufficient memory"},
    {.code = error_code::resource_limit_reached, .text = "Resource limit reached"},
    {.code = error_code::filesystem_error, .text = "Filesystem error"},
    {.code = error_code::crypto_error, .text = "Cryptographic error"},
    {.code = error_code::decrypt_failed, .text = "Decryption failed"},
    {.code = error_code::invalid_format, .text = "Invalid format"},
    {
        .code = error_code::unknown_error,
        .text = "Unclassified error (no specific error code was set)",
    },
    {.code = error_code::not_implemented, .text = "Not implemented"},
    {.code = error_code::internal_error, .text = "Internal error"},
    {.code = error_code::assertion_failed, .text = "Assertion failed"},
    {.code = error_code::invalid_operation, .text = "Invalid operation"},
    {.code = error_code::partial_failure, .text = "Partial failure"},
    {.code = error_code::pst_invalid_header, .text = "Invalid file header"},
    {.code = error_code::pst_unsupported_encryption, .text = "Unsupported encryption"},
    {.code = error_code::pst_corrupted_btree, .text = "Corrupted BTree structure"},
    {.code = error_code::pst_node_not_found, .text = "Node not found"},
    {.code = error_code::pst_block_not_found, .text = "Block not found"},
    {.code = error_code::pst_invalid_heap, .text = "Invalid heap structure"},
    {.code = error_code::pst_property_context_error, .text = "Property context error"},
    {.code = error_code::pst_table_context_error, .text = "Table context error"},
    {.code = error_code::pst_folder_traversal_error, .text = "Folder traversal error"},
    {.code = error_code::pst_item_read_error, .text = "Item read error"},
    {.code = error_code::pst_attachment_error, .text = "Attachment read error"},
    {.code = error_code::pst_decompression_failed, .text = "Block decompression failed"},
    {
        .code = error_code::pst_integrity_check_failed,
        .text = "PST/OST integrity check failed (CRC or signature mismatch)",
    },
    {.code = error_code::mbox_invalid_format, .text = "MBOX invalid format"},
    {.code = error_code::mbox_message_parse_error, .text = "MBOX message parse error"},
    {.code = error_code::email_search_failed, .text = "Email search failed"},
    {.code = error_code::email_export_failed, .text = "Email export failed"},
    {.code = error_code::email_profile_discovery_failed, .text = "Email profile discovery failed"},
    {.code = error_code::email_backup_failed, .text = "Email backup failed"},
    {.code = error_code::email_restore_failed, .text = "Email restore failed"},
};

/// @brief Convert error code to human-readable message
/// @param ec Error code to convert
/// @return String view describing the error
[[nodiscard]] constexpr std::string_view to_string(error_code ec) noexcept {
    const auto it = std::find_if(std::begin(kErrorCodeMessages),
                                 std::end(kErrorCodeMessages),
                                 [ec](const auto& entry) { return entry.code == ec; });
    if (it != std::end(kErrorCodeMessages)) {
        return it->text;
    }
    return "Undefined error";
}

// -- Compile-Time Invariants --------------------------------------------------

inline constexpr int kFileSystemErrorRangeMax = 100;
inline constexpr int kIoErrorRangeMax = 200;
inline constexpr int kHashErrorRangeMax = 300;

/// Verify error_code has int-sized underlying type for ABI stability.
static_assert(sizeof(error_code) == sizeof(int), "error_code must be int-sized for ABI stability.");

/// Verify sentinel values are in expected ranges.
static_assert(static_cast<int>(error_code::success) == 0, "success must be zero.");
static_assert(static_cast<int>(error_code::file_not_found) >= 1 &&
                  static_cast<int>(error_code::file_not_found) < kFileSystemErrorRangeMax,
              "File system errors must be in range [1, 100).");
static_assert(static_cast<int>(error_code::read_error) >= kFileSystemErrorRangeMax &&
                  static_cast<int>(error_code::read_error) < kIoErrorRangeMax,
              "I/O errors must be in range [100, 200).");
static_assert(static_cast<int>(error_code::hash_calculation_failed) >= kIoErrorRangeMax &&
                  static_cast<int>(error_code::hash_calculation_failed) < kHashErrorRangeMax,
              "Hash errors must be in range [200, 300).");
static_assert(static_cast<int>(error_code::unknown_error) >= 900,
              "Generic errors must be in range [900, 1000).");

}  // namespace sak
