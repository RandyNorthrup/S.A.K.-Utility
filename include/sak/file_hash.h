// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_hash.h
/// @brief File hashing utilities with MD5 and SHA-256 support
/// @note Thread-safe, memory-efficient chunked hashing

#pragma once

#include "error_codes.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string>

class QFile;
class QCryptographicHash;

namespace sak {

/// @brief Hash algorithm selection
enum class hash_algorithm {
    md5,    ///< MD5: fast but NOT collision-resistant -- corruption-detection only
            ///< (accidental damage / backup verification), never for adversarial use
    sha256  ///< SHA-256: collision-resistant; the correct general-purpose choice
};

/// @brief Progress callback function type
/// @param bytes_processed Bytes processed so far
/// @param total_bytes Total bytes to process
using hash_progress_callback = std::move_only_function<void(std::size_t, std::size_t)>;

/// @brief File hasher with chunked reading and progress reporting
class file_hasher {
public:
    /// @brief Default chunk size for reading (1MB)
    static constexpr std::size_t DEFAULT_CHUNK_SIZE = 1024 * 1024;

    /// @brief Upper bound for the read chunk. A larger request is clamped down so the value
    /// passed to QFile::read cannot narrow when converted to qint64 and cannot drive an
    /// outsized per-read allocation.
    static constexpr std::size_t MAX_CHUNK_SIZE = 256u * 1024u * 1024u;

    /// @brief Constructor
    /// @param algorithm Hash algorithm to use (defaults to the collision-resistant SHA-256;
    ///        md5 is corruption-detection only and must be requested explicitly)
    /// @param chunk_size Size of chunks to read
    explicit file_hasher(hash_algorithm algorithm = hash_algorithm::sha256,
                         std::size_t chunk_size = DEFAULT_CHUNK_SIZE) noexcept;

    /// @brief Calculate hash of a file
    /// @param file_path Path to file
    /// @param progress Optional progress callback
    /// @param stop_token Optional cancellation token
    /// @return Expected containing hash string or error code
    [[nodiscard]] auto calculateHash(const std::filesystem::path& file_path,
                                     hash_progress_callback progress = nullptr,
                                     const std::stop_token& stop_token = {}) const
        -> std::expected<std::string, error_code>;

    /// @brief Calculate hash of a buffer
    /// @param data Data to hash
    /// @return Expected containing hash string or error code
    [[nodiscard]] auto calculateHash(std::span<const std::byte> data) const
        -> std::expected<std::string, error_code>;

    /// @brief Verify file hash matches expected value
    /// @param file_path Path to file
    /// @param expected_hash Expected hash value
    /// @param stop_token Optional cancellation token
    /// @return Expected containing true if match, false if mismatch, or error code
    [[nodiscard]] auto verifyHash(const std::filesystem::path& file_path,
                                  std::string_view expected_hash,
                                  const std::stop_token& stop_token = {}) const
        -> std::expected<bool, error_code>;

    /// @brief Get current hash algorithm
    /// @return Current algorithm
    [[nodiscard]] hash_algorithm getAlgorithm() const noexcept { return m_algorithm; }

    /// @brief Get current chunk size
    /// @return Current chunk size in bytes
    [[nodiscard]] std::size_t getChunkSize() const noexcept { return m_chunk_size; }

private:
    hash_algorithm m_algorithm;  ///< Hash algorithm to use
    std::size_t m_chunk_size;    ///< Chunk size for reading

    /// @brief Calculate MD5 hash of file
    /// @param file_path Path to file
    /// @param progress Optional progress callback
    /// @param stop_token Optional cancellation token
    /// @return Expected containing hash string or error code
    [[nodiscard]] auto calculateMd5(const std::filesystem::path& file_path,
                                    hash_progress_callback& progress,
                                    const std::stop_token& stop_token) const
        -> std::expected<std::string, error_code>;

    /// @brief Calculate SHA-256 hash of file
    /// @param file_path Path to file
    /// @param progress Optional progress callback
    /// @param stop_token Optional cancellation token
    /// @return Expected containing hash string or error code
    [[nodiscard]] auto calculateSha256(const std::filesystem::path& file_path,
                                       hash_progress_callback& progress,
                                       const std::stop_token& stop_token) const
        -> std::expected<std::string, error_code>;

    /// @brief Calculate MD5 hash of buffer
    /// @param data Data to hash
    /// @return Expected containing hash string or error code
    [[nodiscard]] static auto calculateMd5(std::span<const std::byte> data)
        -> std::expected<std::string, error_code>;

    /// @brief Calculate SHA-256 hash of buffer
    /// @param data Data to hash
    /// @return Expected containing hash string or error code
    [[nodiscard]] static auto calculateSha256(std::span<const std::byte> data)
        -> std::expected<std::string, error_code>;

    /// @brief Hash file content in chunks with progress reporting
    /// @return false if an I/O read error interrupted hashing (the accumulated
    ///         digest is then incomplete and must not be reported as success);
    ///         true on clean end-of-file or a cancellation via @p stop_token.
    [[nodiscard]] bool hashFileInChunks(QFile& file,
                                        QCryptographicHash& hash,
                                        std::reference_wrapper<hash_progress_callback> progress,
                                        const std::stop_token& stop_token) const;
};

/// @brief Convenience function to calculate MD5 hash of a file
/// @param file_path Path to file
/// @return Expected containing hash string or error code
[[nodiscard]] inline auto md5File(const std::filesystem::path& file_path)
    -> std::expected<std::string, error_code> {
    return file_hasher(hash_algorithm::md5).calculateHash(file_path);
}

/// @brief Convenience function to calculate SHA-256 hash of a file
/// @param file_path Path to file
/// @return Expected containing hash string or error code
[[nodiscard]] inline auto sha256File(const std::filesystem::path& file_path)
    -> std::expected<std::string, error_code> {
    return file_hasher(hash_algorithm::sha256).calculateHash(file_path);
}

}  // namespace sak
