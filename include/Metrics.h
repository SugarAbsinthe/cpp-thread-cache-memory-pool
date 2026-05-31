#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace Hosea_memoryPool
{

// 测试和性能测试使用的某一时刻分配器计数快照。
//
// 指标刻意保持简单并使用原子变量，便于在多线程测试中观察分配器。
// 它们不参与正确性判断。
struct MetricsSnapshot
{
    // API 层面的 allocate/deallocate 次数。
    uint64_t allocTotal{0};
    uint64_t freeTotal{0};

    // 两层小对象缓存的命中/未命中计数。
    uint64_t threadHit{0};
    uint64_t threadMiss{0};
    uint64_t centralHit{0};
    uint64_t centralMiss{0};

    // ThreadCache 和 CentralCache 之间批量搬运的统计。
    uint64_t batchFetchBlocks{0};
    uint64_t batchFetchCalls{0};
    uint64_t batchReturnBlocks{0};
    uint64_t batchReturnCalls{0};

    // 锁竞争和页级行为统计。
    uint64_t centralLockSpinCount{0};
    uint64_t spanAllocFromOS{0};
    uint64_t spanReturnToPage{0};
    uint64_t pagesMadvise{0};
    uint64_t spanMergeCount{0};
    uint64_t scavengeCalls{0};
    uint64_t pagesReleasedToOSDelayed{0};

    // 根据 allocate/deallocate 调用近似统计的当前存活字节数。
    uint64_t bytesInUseCurrent{0};
    uint64_t bytesInUsePeak{0};
};

// 轻量级单例指标收集器。
//
// 所有计数都使用 relaxed 原子操作，因为它们只是诊断计数；
// 分配器的正确性决策不依赖这些计数之间的顺序。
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

} // 命名空间 Hosea_memoryPool 结束
