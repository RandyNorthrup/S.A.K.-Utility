// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file cpu_benchmark_worker.cpp
/// @brief CPU benchmark suite implementation

#include "sak/cpu_benchmark_worker.h"

#include "sak/action_constants.h"
#include "sak/dedicated_threads.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/reproducible_random.h"

#include <QElapsedTimer>
#include <QtConcurrent>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <random>
#include <thread>
#include <vector>

#include <zlib.h>

namespace sak {

// ============================================================================
// Baseline reference times (ms) -- Intel i5-12400 single-thread
// ============================================================================

namespace {

constexpr double kBaselinePrimeSieveMs = 120.0;
constexpr double kBaselineMatrixMultiplyMs = 350.0;
constexpr double kBaselineZlibCompressionMs = 280.0;
constexpr double kBaselineAesEncryptionMs = 180.0;
constexpr int kBenchmarkStepTotal = 6;
constexpr int kProgressStepMatrix = 1;
constexpr int kProgressStepZlib = 2;
constexpr int kProgressStepAes = 3;
constexpr int kProgressStepMultiThread = 4;
constexpr int kProgressStepScoring = 5;
constexpr double kBenchmarkMillisecondsPerSecond = 1000.0;
constexpr double kNanosecondsPerMillisecond = 1'000'000.0;
constexpr double kGigaScale = 1'000'000'000.0;
constexpr double kMatrixOperationMultiplier = 2.0;
constexpr uint64_t kSmallestPrime = 2;
constexpr unsigned int kMatrixRandomSeed = 42;
constexpr unsigned int kZlibRandomSeed = 123;
constexpr unsigned int kAesRandomSeed = 456;
constexpr size_t kPatternModulo = 256;
constexpr size_t kPatternRandomSpan = 128;
constexpr uint32_t kByteMask = 0xFF;
constexpr size_t kAesBlockBytes = 16;
constexpr int kAesRounds = 10;
constexpr uint64_t kMultiThreadPrimeLimit = 2'000'000;
constexpr int kMultiThreadMatrixSize = 256;
constexpr double kMinScoreTimeMs = 0.001;
constexpr double kGeometricMeanExponent = 0.25;
constexpr double kBaselineScore = 1000.0;
constexpr double kPercentScale = 100.0;

/// @brief Compute one row of C = A x B (ikj order for cache-friendly B access)
void multiplyMatrixRow(const std::vector<double>& a,
                       const std::vector<double>& b,
                       std::vector<double>& c,
                       int row,
                       int n) {
    for (int k = 0; k < n; ++k) {
        const double a_ik = a[(row * n) + k];
        for (int j = 0; j < n; ++j) {
            c[(row * n) + j] += a_ik * b[(k * n) + j];
        }
    }
}

/// AES S-Box (simplified; used for byte-level permutation workload)
alignas(64) constexpr uint8_t kAesSBox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

}  // anonymous namespace

// ============================================================================
// Construction
// ============================================================================

CpuBenchmarkWorker::CpuBenchmarkWorker(QObject* parent) : WorkerBase(parent) {}

// ============================================================================
// WorkerBase Override
// ============================================================================

auto CpuBenchmarkWorker::execute() -> std::expected<void, sak::error_code> {
    logInfo("Starting CPU benchmark suite");
    m_result = CpuBenchmarkResult{};
    // Clamp once to >=1 (hardware_concurrency() returns 0 when "not computable") and reuse
    // this single value for the reported thread_count, the multi-thread pass, and scoring --
    // otherwise a 0 leaks into calculateScores and forces multi_thread_score to 0 even though
    // the multi-thread pass actually ran.
    m_result.thread_count = std::max(1U, std::thread::hardware_concurrency());

    if (auto single_thread_result = runSingleThreadBenchmarks(); !single_thread_result) {
        return single_thread_result;
    }
    updateDerivedMetrics();

    if (auto multi_thread_result = runMultiThreadBenchmark(); !multi_thread_result) {
        return multi_thread_result;
    }

    reportProgress(kProgressStepScoring, kBenchmarkStepTotal, "Calculating scores...");
    calculateScores();
    m_result.timestamp = QDateTime::currentDateTime();

    logInfo("CPU benchmark complete -- ST: {}, MT: {}",
            m_result.single_thread_score,
            m_result.multi_thread_score);

    Q_EMIT benchmarkComplete(m_result);

    return {};
}

std::expected<void, sak::error_code> CpuBenchmarkWorker::runSingleThreadBenchmarks() {
    reportProgress(sak::progress::kStart, kBenchmarkStepTotal, "Running prime sieve benchmark...");
    if (checkStop()) {
        return std::unexpected(sak::error_code::operation_cancelled);
    }
    m_result.prime_sieve_time_ms = runPrimeSieve();

    reportProgress(kProgressStepMatrix,
                   kBenchmarkStepTotal,
                   "Running matrix multiplication benchmark...");
    if (checkStop()) {
        return std::unexpected(sak::error_code::operation_cancelled);
    }
    m_result.matrix_multiply_time_ms = runMatrixMultiply();

    reportProgress(kProgressStepZlib, kBenchmarkStepTotal, "Running ZLIB compression benchmark...");
    if (checkStop()) {
        return std::unexpected(sak::error_code::operation_cancelled);
    }
    m_result.zlib_compression_time_ms = runZlibCompression();
    // A non-positive throughput means compress2 returned non-Z_OK: the subtest
    // produced no valid measurement, so fail the whole benchmark rather than scoring
    // a failed compression.
    if (m_zlib_throughput_mbps <= 0.0) {
        return std::unexpected(sak::error_code::execution_failed);
    }

    reportProgress(kProgressStepAes, kBenchmarkStepTotal, "Running AES encryption benchmark...");
    if (checkStop()) {
        return std::unexpected(sak::error_code::operation_cancelled);
    }
    m_result.aes_encryption_time_ms = runAesEncryption();

    return {};
}

void CpuBenchmarkWorker::updateDerivedMetrics() {
    m_result.zlib_throughput_mbps = m_zlib_throughput_mbps;
    m_result.aes_throughput_mbps = m_aes_throughput_mbps;

    const double elapsed_sec = m_result.matrix_multiply_time_ms / kBenchmarkMillisecondsPerSecond;
    const double matrix_size = static_cast<double>(kDefaultMatrixSize);
    const double ops = kMatrixOperationMultiplier * matrix_size * matrix_size * matrix_size;
    m_matrix_gflops = (elapsed_sec > 0.0) ? (ops / elapsed_sec / kGigaScale) : 0.0;
    m_result.matrix_gflops = m_matrix_gflops;
}

std::expected<void, sak::error_code> CpuBenchmarkWorker::runMultiThreadBenchmark() {
    reportProgress(kProgressStepMultiThread,
                   kBenchmarkStepTotal,
                   "Running multi-threaded benchmark...");
    if (checkStop()) {
        return std::unexpected(sak::error_code::operation_cancelled);
    }

    // m_result.thread_count was already clamped to >=1 in execute() (hardware_concurrency()
    // may return 0 = "not computable"). Reuse that single value so the pass runs one thread
    // instead of tripping runMultiThreaded's Q_ASSERT_X(>0), which would abort a Debug build
    // (0xC0000409) -- reachable when this worker is driven headless off the GUI thread.
    const int hw_threads = static_cast<int>(m_result.thread_count);
    const double mt_total = runMultiThreaded(hw_threads);

    // Scaling efficiency compares the SAME per-thread workload run once single-threaded
    // (m_mt_single_ref_ms, measured inside runMultiThreaded) against the wall time to run
    // hw_threads of them at once. Perfect linear scaling finishes all of them in the time
    // of one, so efficiency = single_ref / parallel_time, clamped to [0, 1]. The old formula
    // divided the full four-test single-thread total by the two-test parallel time, which is
    // neither a speedup nor a scaling ratio.
    if (mt_total > 0.0) {
        m_result.thread_scaling_efficiency = std::clamp(m_mt_single_ref_ms / mt_total, 0.0, 1.0);
    }

    return {};
}

// ============================================================================
// Individual Benchmarks
// ============================================================================

double CpuBenchmarkWorker::runPrimeSieve(uint64_t limit) {
    // Invariant: this private helper has exactly two callers, both in this file, and both
    // pass a compile-time constant -- runSingleThreadBenchmarks takes the
    // kDefaultPrimeSieveLimit default and runMultiThreaded passes kMultiThreadPrimeLimit.
    Q_ASSERT_X(limit >= kSmallestPrime, "runPrimeSieve", "limit must be >= 2");
    // Sieve of Eratosthenes -- stresses integer arithmetic + memory
    QElapsedTimer timer;
    timer.start();

    std::vector<bool> sieve(limit + 1, true);
    sieve[0] = sieve[1] = false;

    const uint64_t sqrt_limit = static_cast<uint64_t>(std::sqrt(static_cast<double>(limit)));

    for (uint64_t i = kSmallestPrime; i <= sqrt_limit; ++i) {
        if (!sieve[i]) {
            continue;
        }
        for (uint64_t j = i * i; j <= limit; j += i) {
            sieve[j] = false;
        }
    }

    // Count primes (prevents optimizer from eliding the work)
    const auto count = std::count(sieve.begin(), sieve.end(), true);

    const double elapsed_ms = static_cast<double>(timer.nsecsElapsed()) /
                              kNanosecondsPerMillisecond;
    logInfo("Prime sieve ({} primes up to {}) completed in {:.1f} ms", count, limit, elapsed_ms);
    return elapsed_ms;
}

double CpuBenchmarkWorker::runMatrixMultiply(int size) {
    // Invariant: this private helper has exactly two callers, both in this file, and both
    // pass a compile-time constant -- runSingleThreadBenchmarks takes the kDefaultMatrixSize
    // default and runMultiThreaded passes kMultiThreadMatrixSize.
    Q_ASSERT_X(size > 0, "runMatrixMultiply", "matrix size must be positive");
    // Dense matrix multiply C = A x B -- stresses FP pipeline + cache
    const int element_count = size;
    const std::size_t cell_count = static_cast<std::size_t>(element_count) * element_count;
    std::vector<double> a(cell_count);
    std::vector<double> b(cell_count);
    std::vector<double> c(cell_count, 0.0);

    // Deterministic init with fixed seed for reproducibility
    auto rng = reproducibleEngine<std::mt19937>(kMatrixRandomSeed);
    std::uniform_real_distribution<double> dist(-1.0, 1.0);

    std::ranges::generate(a, [&]() { return dist(rng); });
    std::ranges::generate(b, [&]() { return dist(rng); });

    QElapsedTimer timer;
    timer.start();

    // ikj loop order for cache-friendly access of B
    for (int i = 0; i < element_count; ++i) {
        multiplyMatrixRow(a, b, c, i, element_count);
    }

    const double elapsed_ms = static_cast<double>(timer.nsecsElapsed()) /
                              kNanosecondsPerMillisecond;

    // GFLOPS = 2*N^3 / (time_sec * 10^9)
    const double ops = kMatrixOperationMultiplier * static_cast<double>(element_count) *
                       element_count * element_count;
    const double gflops = (elapsed_ms > 0.0)
                              ? (ops / (elapsed_ms / kBenchmarkMillisecondsPerSecond) / kGigaScale)
                              : 0.0;

    // Prevent optimizer from eliding c
    const volatile double sink = c[0];
    (void)sink;

    logInfo("Matrix {}x{} multiply completed in {:.1f} ms ({:.2f} GFLOPS)",
            element_count,
            element_count,
            elapsed_ms,
            gflops);
    return elapsed_ms;
}

double CpuBenchmarkWorker::runZlibCompression(int data_size_mb) {
    // Invariant: runSingleThreadBenchmarks is this private helper's only caller and takes
    // the kDefaultZlibDataSizeMb default.
    Q_ASSERT_X(data_size_mb > 0, "runZlibCompression", "data_size_mb must be positive");
    // Reset the throughput channel so a failed compression cannot leave a stale,
    // positive value behind: runSingleThreadBenchmarks reads it back as the
    // pass/fail signal for this subtest.
    m_zlib_throughput_mbps = 0.0;
    const size_t data_size = static_cast<size_t>(data_size_mb) * sak::kBytesPerMB;

    // Generate compressible data (mixed patterns)
    std::vector<uint8_t> input(data_size);
    auto rng = reproducibleEngine<std::mt19937>(kZlibRandomSeed);
    for (size_t i = 0; i < data_size; ++i) {
        // Mix of random and repeating patterns for realistic compressibility
        if (i % kPatternModulo < kPatternRandomSpan) {
            input[i] = static_cast<uint8_t>(rng() & kByteMask);
        } else {
            input[i] = static_cast<uint8_t>(i & kByteMask);
        }
    }

    // Output buffer (worst case: slightly larger than input)
    uLongf compressed_size = compressBound(static_cast<uLong>(data_size));
    std::vector<uint8_t> output(compressed_size);

    QElapsedTimer timer;
    timer.start();

    const int ret = compress2(output.data(),
                              &compressed_size,
                              input.data(),
                              static_cast<uLong>(data_size),
                              Z_DEFAULT_COMPRESSION);

    const double elapsed_ms = static_cast<double>(timer.nsecsElapsed()) /
                              kNanosecondsPerMillisecond;

    if (ret != Z_OK) {
        // Leave m_zlib_throughput_mbps at 0.0 so the caller fails the benchmark
        // instead of scoring the elapsed time of a compression that never produced
        // valid output.
        logError("ZLIB compression failed with code {}", ret);
        return elapsed_ms;
    }

    const double ratio = static_cast<double>(data_size) / static_cast<double>(compressed_size);
    m_zlib_throughput_mbps = static_cast<double>(data_size) / sak::kBytesPerMBf /
                             (elapsed_ms / kBenchmarkMillisecondsPerSecond);

    logInfo("ZLIB: {} MB compressed in {:.1f} ms ({:.1f} MB/s, {:.2f}x ratio)",
            data_size_mb,
            elapsed_ms,
            m_zlib_throughput_mbps,
            ratio);
    return elapsed_ms;
}

double CpuBenchmarkWorker::runAesEncryption(int data_size_mb) {
    // Invariant: runSingleThreadBenchmarks is this private helper's only caller and takes
    // the kDefaultAesDataSizeMb default.
    Q_ASSERT_X(data_size_mb > 0, "runAesEncryption", "data_size_mb must be positive");
    const size_t data_size = static_cast<size_t>(data_size_mb) * sak::kBytesPerMB;

    // Generate random data
    std::vector<uint8_t> data(data_size);
    auto rng = reproducibleEngine<std::mt19937>(kAesRandomSeed);
    for (size_t i = 0; i < data_size; ++i) {
        data[i] = static_cast<uint8_t>(rng() & kByteMask);
    }

    // Fixed key schedule (16 bytes for AES-128)
    alignas(kAesBlockBytes) const uint8_t key[kAesBlockBytes] = {0x2b,
                                                                 0x7e,
                                                                 0x15,
                                                                 0x16,
                                                                 0x28,
                                                                 0xae,
                                                                 0xd2,
                                                                 0xa6,
                                                                 0xab,
                                                                 0xf7,
                                                                 0x15,
                                                                 0x88,
                                                                 0x09,
                                                                 0xcf,
                                                                 0x4f,
                                                                 0x3c};

    QElapsedTimer timer;
    timer.start();

    // S-box substitution + key XOR proxy (NOT a real AES cipher): a byte-permutation
    // workload representative of encryption-style CPU load without a full AES implementation.
    // The figure below is a substitution-proxy throughput, not AES-128 cipher throughput.
    // Processes data in 16-byte blocks, applying SubBytes + AddRoundKey x 10 rounds.
    for (size_t block = 0; block + kAesBlockBytes <= data_size; block += kAesBlockBytes) {
        for (int round = 0; round < kAesRounds; ++round) {
            for (size_t block_index = 0; block_index < kAesBlockBytes; ++block_index) {
                data[block + block_index] = kAesSBox[data[block + block_index]] ^ key[block_index];
            }
        }
    }

    const double elapsed_ms = static_cast<double>(timer.nsecsElapsed()) /
                              kNanosecondsPerMillisecond;

    // Prevent optimizer from eliding
    const volatile uint8_t sink = data[0];
    (void)sink;

    m_aes_throughput_mbps = static_cast<double>(data_size) / sak::kBytesPerMBf /
                            (elapsed_ms / kBenchmarkMillisecondsPerSecond);

    logInfo("S-box substitution proxy: {} MB in {:.1f} ms ({:.1f} MB/s, NOT real AES)",
            data_size_mb,
            elapsed_ms,
            m_aes_throughput_mbps);
    return elapsed_ms;
}

double CpuBenchmarkWorker::runMultiThreaded(int thread_count) {
    // Invariant: runMultiThreadBenchmark is this private helper's only caller and passes
    // m_result.thread_count, which execute() clamped to std::max(1U, hardware_concurrency()).
    Q_ASSERT_X(thread_count > 0, "runMultiThreaded", "thread_count must be positive");
    // The per-thread workload is a REDUCED prime sieve + matrix multiply (smaller than the
    // single-thread suite), chosen to keep the parallel pass short. To make the scaling
    // number valid, the SAME workload is first timed once single-threaded as a reference,
    // then run thread_count times in parallel; runMultiThreadBenchmark compares the two
    // matched measurements.
    const auto per_thread_workload = [this]() {
        (void)runPrimeSieve(kMultiThreadPrimeLimit);
        (void)runMatrixMultiply(kMultiThreadMatrixSize);
    };

    // Single-thread reference: one unit of the identical workload.
    QElapsedTimer ref_timer;
    ref_timer.start();
    per_thread_workload();
    m_mt_single_ref_ms = static_cast<double>(ref_timer.nsecsElapsed()) / kNanosecondsPerMillisecond;

    // Parallel pass: thread_count units of the same workload at once, each on a thread of its
    // own. std::async ran them on the process's shared thread pool, which they filled for the
    // whole pass: a child process the app was waiting on did not return until it ended. The
    // threads join before this frame returns, so none can outlive `this`.
    QElapsedTimer timer;
    timer.start();

    DedicatedThreads threads;
    for (int thread_index = 0; thread_index < thread_count; ++thread_index) {
        threads.launch(per_thread_workload);
    }
    threads.joinAll();

    const double elapsed_ms = static_cast<double>(timer.nsecsElapsed()) /
                              kNanosecondsPerMillisecond;
    logInfo(
        "Multi-threaded benchmark ({} threads, {:.1f} ms single-thread reference) "
        "completed in {:.1f} ms",
        thread_count,
        m_mt_single_ref_ms,
        elapsed_ms);
    return elapsed_ms;
}

void CpuBenchmarkWorker::calculateScores() {
    // Single-thread score: geometric mean of individual ratios x 1000
    const double prime_ratio = kBaselinePrimeSieveMs /
                               std::max(m_result.prime_sieve_time_ms, kMinScoreTimeMs);
    const double matrix_ratio = kBaselineMatrixMultiplyMs /
                                std::max(m_result.matrix_multiply_time_ms, kMinScoreTimeMs);
    const double zlib_ratio = kBaselineZlibCompressionMs /
                              std::max(m_result.zlib_compression_time_ms, kMinScoreTimeMs);
    const double aes_ratio = kBaselineAesEncryptionMs /
                             std::max(m_result.aes_encryption_time_ms, kMinScoreTimeMs);

    const double geometric_mean = std::pow(prime_ratio * matrix_ratio * zlib_ratio * aes_ratio,
                                           kGeometricMeanExponent);

    m_result.single_thread_score = static_cast<int>(geometric_mean * kBaselineScore);

    // Multi-thread score: single_thread x thread_count x efficiency. Reuse the clamped
    // thread_count computed in execute() so an unknown (0) core count cannot zero the score.
    const int hw_threads = static_cast<int>(m_result.thread_count);
    m_result.multi_thread_score = static_cast<int>(m_result.single_thread_score *
                                                   static_cast<double>(hw_threads) *
                                                   m_result.thread_scaling_efficiency);

    logInfo("Scores -- ST: {}, MT: {}, Scaling: {:.1f}%",
            m_result.single_thread_score,
            m_result.multi_thread_score,
            m_result.thread_scaling_efficiency * kPercentScale);
}

}  // namespace sak
