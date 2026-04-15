#include "../include/Metrics.h"

namespace Hosea_memoryPool
{

Metrics& Metrics::getInstance()
{
    static Metrics instance;
    return instance;
}

void Metrics::updatePeak(uint64_t candidate)
{
    // Peak bytes are updated with a CAS loop so concurrent allocators cannot
    // overwrite a larger peak with a smaller observation.
    uint64_t observed = bytesInUsePeak_.load(std::memory_order_relaxed);
    while (candidate > observed &&
           !bytesInUsePeak_.compare_exchange_weak(
               observed, candidate,
               std::memory_order_relaxed,
               std::memory_order_relaxed))
    {
    }
}

void Metrics::recordAllocate(size_t bytes)
{
    // Metrics are observational only. Relaxed ordering keeps the hot path
    // cheaper while preserving atomic increments.
    allocTotal_.fetch_add(1, std::memory_order_relaxed);
    const uint64_t current =
        bytesInUseCurrent_.fetch_add(static_cast<uint64_t>(bytes), std::memory_order_relaxed)
        + static_cast<uint64_t>(bytes);
    updatePeak(current);
}

void Metrics::recordDeallocate(size_t bytes)
{
    freeTotal_.fetch_add(1, std::memory_order_relaxed);

    // Saturate at zero to keep diagnostics stable even if a caller supplies an
    // inconsistent size during experiments.
    uint64_t current = bytesInUseCurrent_.load(std::memory_order_relaxed);
    while (true)
    {
        const uint64_t next = (current >= bytes)
            ? (current - static_cast<uint64_t>(bytes))
            : 0;
        if (bytesInUseCurrent_.compare_exchange_weak(
                current, next,
                std::memory_order_relaxed,
                std::memory_order_relaxed))
        {
            break;
        }
    }
}

void Metrics::recordThreadHit()
{
    threadHit_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordThreadMiss()
{
    threadMiss_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordCentralHit()
{
    centralHit_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordCentralMiss()
{
    centralMiss_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordBatchFetch(size_t blocks)
{
    if (blocks == 0)
    {
        return;
    }
    batchFetchCalls_.fetch_add(1, std::memory_order_relaxed);
    batchFetchBlocks_.fetch_add(static_cast<uint64_t>(blocks), std::memory_order_relaxed);
}

void Metrics::recordBatchReturn(size_t blocks)
{
    if (blocks == 0)
    {
        return;
    }
    batchReturnCalls_.fetch_add(1, std::memory_order_relaxed);
    batchReturnBlocks_.fetch_add(static_cast<uint64_t>(blocks), std::memory_order_relaxed);
}

void Metrics::recordCentralLockSpins(size_t spins)
{
    if (spins == 0)
    {
        return;
    }
    centralLockSpinCount_.fetch_add(static_cast<uint64_t>(spins), std::memory_order_relaxed);
}

void Metrics::recordSpanAllocFromOS()
{
    spanAllocFromOS_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordSpanReturnToPage()
{
    spanReturnToPage_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordPagesMadvise(size_t pages)
{
    if (pages == 0)
    {
        return;
    }
    pagesMadvise_.fetch_add(static_cast<uint64_t>(pages), std::memory_order_relaxed);
}

void Metrics::recordSpanMerge()
{
    spanMergeCount_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordScavengeCall()
{
    scavengeCalls_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordPagesReleasedToOSDelayed(size_t pages)
{
    if (pages == 0)
    {
        return;
    }
    pagesReleasedToOSDelayed_.fetch_add(static_cast<uint64_t>(pages), std::memory_order_relaxed);
}

MetricsSnapshot Metrics::snapshot() const
{
    MetricsSnapshot s;
    s.allocTotal = allocTotal_.load(std::memory_order_relaxed);
    s.freeTotal = freeTotal_.load(std::memory_order_relaxed);
    s.threadHit = threadHit_.load(std::memory_order_relaxed);
    s.threadMiss = threadMiss_.load(std::memory_order_relaxed);
    s.centralHit = centralHit_.load(std::memory_order_relaxed);
    s.centralMiss = centralMiss_.load(std::memory_order_relaxed);
    s.batchFetchBlocks = batchFetchBlocks_.load(std::memory_order_relaxed);
    s.batchFetchCalls = batchFetchCalls_.load(std::memory_order_relaxed);
    s.batchReturnBlocks = batchReturnBlocks_.load(std::memory_order_relaxed);
    s.batchReturnCalls = batchReturnCalls_.load(std::memory_order_relaxed);
    s.centralLockSpinCount = centralLockSpinCount_.load(std::memory_order_relaxed);
    s.spanAllocFromOS = spanAllocFromOS_.load(std::memory_order_relaxed);
    s.spanReturnToPage = spanReturnToPage_.load(std::memory_order_relaxed);
    s.pagesMadvise = pagesMadvise_.load(std::memory_order_relaxed);
    s.spanMergeCount = spanMergeCount_.load(std::memory_order_relaxed);
    s.scavengeCalls = scavengeCalls_.load(std::memory_order_relaxed);
    s.pagesReleasedToOSDelayed = pagesReleasedToOSDelayed_.load(std::memory_order_relaxed);
    s.bytesInUseCurrent = bytesInUseCurrent_.load(std::memory_order_relaxed);
    s.bytesInUsePeak = bytesInUsePeak_.load(std::memory_order_relaxed);
    return s;
}

void Metrics::reset()
{
    allocTotal_.store(0, std::memory_order_relaxed);
    freeTotal_.store(0, std::memory_order_relaxed);
    threadHit_.store(0, std::memory_order_relaxed);
    threadMiss_.store(0, std::memory_order_relaxed);
    centralHit_.store(0, std::memory_order_relaxed);
    centralMiss_.store(0, std::memory_order_relaxed);
    batchFetchBlocks_.store(0, std::memory_order_relaxed);
    batchFetchCalls_.store(0, std::memory_order_relaxed);
    batchReturnBlocks_.store(0, std::memory_order_relaxed);
    batchReturnCalls_.store(0, std::memory_order_relaxed);
    centralLockSpinCount_.store(0, std::memory_order_relaxed);
    spanAllocFromOS_.store(0, std::memory_order_relaxed);
    spanReturnToPage_.store(0, std::memory_order_relaxed);
    pagesMadvise_.store(0, std::memory_order_relaxed);
    spanMergeCount_.store(0, std::memory_order_relaxed);
    scavengeCalls_.store(0, std::memory_order_relaxed);
    pagesReleasedToOSDelayed_.store(0, std::memory_order_relaxed);
    bytesInUseCurrent_.store(0, std::memory_order_relaxed);
    bytesInUsePeak_.store(0, std::memory_order_relaxed);
}

} // namespace Hosea_memoryPool
