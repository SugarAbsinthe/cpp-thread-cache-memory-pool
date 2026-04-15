#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace Hosea_memoryPool
{

// Point-in-time allocator counters used by tests and benchmarks.
//
// Metrics are intentionally simple and atomic so the allocator can be observed
// under multi-threaded tests. They are not required for correctness.
struct MetricsSnapshot
{
    // API-level allocation/free counts.
    uint64_t allocTotal{0};
    uint64_t freeTotal{0};

    // Cache hit/miss counters for the two small-object cache layers.
    uint64_t threadHit{0};
    uint64_t threadMiss{0};
    uint64_t centralHit{0};
    uint64_t centralMiss{0};

    // Batch movement statistics between ThreadCache and CentralCache.
    uint64_t batchFetchBlocks{0};
    uint64_t batchFetchCalls{0};
    uint64_t batchReturnBlocks{0};
    uint64_t batchReturnCalls{0};

    // Contention and page-level behavior.
    uint64_t centralLockSpinCount{0};
    uint64_t spanAllocFromOS{0};
    uint64_t spanReturnToPage{0};
    uint64_t pagesMadvise{0};
    uint64_t spanMergeCount{0};
    uint64_t scavengeCalls{0};
    uint64_t pagesReleasedToOSDelayed{0};

    // Approximate live bytes tracked by allocation/deallocation calls.
    uint64_t bytesInUseCurrent{0};
    uint64_t bytesInUsePeak{0};
};

// Lightweight singleton metrics collector.
//
// All counters use relaxed atomics because they are diagnostic counters; no
// allocator correctness decision depends on their ordering.
class Metrics
{
public:
    static Metrics& getInstance();

    void reset();
    MetricsSnapshot snapshot() const;

    void recordAllocate(size_t bytes);
    void recordDeallocate(size_t bytes);

    void recordThreadHit();
    void recordThreadMiss();
    void recordCentralHit();
    void recordCentralMiss();

    void recordBatchFetch(size_t blocks);
    void recordBatchReturn(size_t blocks);

    void recordCentralLockSpins(size_t spins);
    void recordSpanAllocFromOS();
    void recordSpanReturnToPage();
    void recordPagesMadvise(size_t pages);
    void recordSpanMerge();
    void recordScavengeCall();
    void recordPagesReleasedToOSDelayed(size_t pages);

private:
    Metrics() = default;
    void updatePeak(uint64_t candidate);

private:
    std::atomic<uint64_t> allocTotal_{0};
    std::atomic<uint64_t> freeTotal_{0};
    std::atomic<uint64_t> threadHit_{0};
    std::atomic<uint64_t> threadMiss_{0};
    std::atomic<uint64_t> centralHit_{0};
    std::atomic<uint64_t> centralMiss_{0};
    std::atomic<uint64_t> batchFetchBlocks_{0};
    std::atomic<uint64_t> batchFetchCalls_{0};
    std::atomic<uint64_t> batchReturnBlocks_{0};
    std::atomic<uint64_t> batchReturnCalls_{0};
    std::atomic<uint64_t> centralLockSpinCount_{0};
    std::atomic<uint64_t> spanAllocFromOS_{0};
    std::atomic<uint64_t> spanReturnToPage_{0};
    std::atomic<uint64_t> pagesMadvise_{0};
    std::atomic<uint64_t> spanMergeCount_{0};
    std::atomic<uint64_t> scavengeCalls_{0};
    std::atomic<uint64_t> pagesReleasedToOSDelayed_{0};
    std::atomic<uint64_t> bytesInUseCurrent_{0};
    std::atomic<uint64_t> bytesInUsePeak_{0};
};

} // namespace Hosea_memoryPool
