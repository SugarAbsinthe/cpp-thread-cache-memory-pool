#include "../include/MemoryPool.h"
#include "../include/Metrics.h"
#include "../include/PageCache.h"
#include <iostream>
#include <vector>
#include <thread>
#include <cassert>
#include <cstring>
#include <cstdint>
#include <random>
#include <algorithm>
#include <atomic>
#include <iomanip>

using namespace Hosea_memoryPool;

namespace
{

double safeRate(uint64_t numerator, uint64_t denominator)
{
    if (denominator == 0)
    {
        return 0.0;
    }
    return 100.0 * static_cast<double>(numerator) / static_cast<double>(denominator);
}

double safeAvg(uint64_t total, uint64_t calls)
{
    if (calls == 0)
    {
        return 0.0;
    }
    return static_cast<double>(total) / static_cast<double>(calls);
}

void printMetricsSummary(const char* title)
{
    const MetricsSnapshot m = Metrics::getInstance().snapshot();
    const uint64_t threadAccess = m.threadHit + m.threadMiss;
    const uint64_t centralAccess = m.centralHit + m.centralMiss;

    std::cout << "\n=== " << title << " ===" << std::endl;
    std::cout << "alloc/free total: " << m.allocTotal << " / " << m.freeTotal << std::endl;
    std::cout << "thread hit/miss: " << m.threadHit << " / " << m.threadMiss
              << " (hit rate " << std::fixed << std::setprecision(2)
              << safeRate(m.threadHit, threadAccess) << "%)" << std::endl;
    std::cout << "central hit/miss: " << m.centralHit << " / " << m.centralMiss
              << " (hit rate " << std::fixed << std::setprecision(2)
              << safeRate(m.centralHit, centralAccess) << "%)" << std::endl;
    std::cout << "batch fetch blocks/calls/avg: " << m.batchFetchBlocks << " / "
              << m.batchFetchCalls << " / " << std::fixed << std::setprecision(2)
              << safeAvg(m.batchFetchBlocks, m.batchFetchCalls) << std::endl;
    std::cout << "batch return blocks/calls/avg: " << m.batchReturnBlocks << " / "
              << m.batchReturnCalls << " / " << std::fixed << std::setprecision(2)
              << safeAvg(m.batchReturnBlocks, m.batchReturnCalls) << std::endl;
    std::cout << "central lock spins: " << m.centralLockSpinCount << std::endl;
    std::cout << "span alloc from OS: " << m.spanAllocFromOS << std::endl;
    std::cout << "span return to page: " << m.spanReturnToPage << std::endl;
    std::cout << "pages madvise: " << m.pagesMadvise << std::endl;
    std::cout << "span merges: " << m.spanMergeCount << std::endl;
    std::cout << "scavenge calls: " << m.scavengeCalls << std::endl;
    std::cout << "pages released delayed: " << m.pagesReleasedToOSDelayed << std::endl;
    std::cout << "bytes in use current/peak: " << m.bytesInUseCurrent << " / "
              << m.bytesInUsePeak << std::endl;
}

} // 匿名命名空间结束

void testPageCacheBidirectionalMerge()
{
    std::cout << "Running PageCache bidirectional merge test..." << std::endl;
    Metrics::getInstance().reset();
    PageCache& pageCache = PageCache::getInstance();

    void* whole = pageCache.allocateSpan(5);
    assert(whole != nullptr);
    pageCache.deallocateSpan(whole, 5);

    void* leftGuard = pageCache.allocateSpan(1);
    void* p1 = pageCache.allocateSpan(1);
    void* p2 = pageCache.allocateSpan(1);
    void* p3 = pageCache.allocateSpan(1);
    void* rightGuard = pageCache.allocateSpan(1);
    assert(leftGuard && p1 && p2 && p3 && rightGuard);

    const uintptr_t g1 = reinterpret_cast<uintptr_t>(leftGuard);
    const uintptr_t a = reinterpret_cast<uintptr_t>(p1);
    const uintptr_t b = reinterpret_cast<uintptr_t>(p2);
    const uintptr_t c = reinterpret_cast<uintptr_t>(p3);
    const uintptr_t g2 = reinterpret_cast<uintptr_t>(rightGuard);
    assert(a == g1 + PageCache::PAGE_SIZE);
    assert(b == a + PageCache::PAGE_SIZE);
    assert(c == b + PageCache::PAGE_SIZE);
    assert(g2 == c + PageCache::PAGE_SIZE);

    pageCache.deallocateSpan(p1, 1);
    pageCache.deallocateSpan(p3, 1);
    const uint64_t mergeBeforeMiddleFree = Metrics::getInstance().snapshot().spanMergeCount;
    pageCache.deallocateSpan(p2, 1);

    const MetricsSnapshot metrics = Metrics::getInstance().snapshot();
    assert(metrics.spanMergeCount >= mergeBeforeMiddleFree + 2);

    pageCache.deallocateSpan(leftGuard, 1);
    pageCache.deallocateSpan(rightGuard, 1);

    std::cout << "PageCache bidirectional merge test passed!" << std::endl;
}

void testPageCacheDelayedReclaim()
{
    std::cout << "Running PageCache delayed reclaim test..." << std::endl;
    PageCache& pageCache = PageCache::getInstance();

    // 先做一次超阈值回收，将 PageCache 状态收敛到低水位附近，避免历史状态干扰测试。
    {
        std::vector<void*> tmp;
        tmp.reserve(PageCache::SCAVENGE_HIGH_WATERMARK_PAGES + 256);
        for (size_t i = 0; i < PageCache::SCAVENGE_HIGH_WATERMARK_PAGES + 256; ++i)
        {
            void* p = pageCache.allocateSpan(1);
            assert(p != nullptr);
            tmp.push_back(p);
        }
        for (void* p : tmp)
        {
            pageCache.deallocateSpan(p, 1);
        }
    }

    Metrics::getInstance().reset();

    // 低于高水位：不应触发延迟回收
    std::vector<void*> light;
    light.reserve(96);
    for (size_t i = 0; i < 96; ++i)
    {
        void* p = pageCache.allocateSpan(1);
        assert(p != nullptr);
        light.push_back(p);
    }
    for (void* p : light)
    {
        pageCache.deallocateSpan(p, 1);
    }

    MetricsSnapshot lowSnapshot = Metrics::getInstance().snapshot();
    assert(lowSnapshot.scavengeCalls == 0);
    assert(lowSnapshot.pagesReleasedToOSDelayed == 0);

    Metrics::getInstance().reset();

    // 超过高水位：应触发 scavenge + madvise。
    const size_t heavyCount = PageCache::SCAVENGE_HIGH_WATERMARK_PAGES + 192;
    std::vector<void*> heavy;
    heavy.reserve(heavyCount);
    for (size_t i = 0; i < heavyCount; ++i)
    {
        void* p = pageCache.allocateSpan(1);
        assert(p != nullptr);
        heavy.push_back(p);
    }
    for (void* p : heavy)
    {
        pageCache.deallocateSpan(p, 1);
    }

    MetricsSnapshot highSnapshot = Metrics::getInstance().snapshot();
    assert(highSnapshot.scavengeCalls > 0);
    assert(highSnapshot.pagesReleasedToOSDelayed > 0);
    assert(highSnapshot.pagesMadvise >= highSnapshot.pagesReleasedToOSDelayed);

    // 被延迟回收后再次分配，读写应正常。
    void* reuse = pageCache.allocateSpan(1);
    assert(reuse != nullptr);
    auto* bytes = static_cast<unsigned char*>(reuse);
    for (size_t i = 0; i < PageCache::PAGE_SIZE; ++i)
    {
        bytes[i] = static_cast<unsigned char>(i % 251);
    }
    for (size_t i = 0; i < PageCache::PAGE_SIZE; ++i)
    {
        assert(bytes[i] == static_cast<unsigned char>(i % 251));
    }
    pageCache.deallocateSpan(reuse, 1);

    std::cout << "PageCache delayed reclaim test passed!" << std::endl;
}

void testSizeClassBoundaries()
{
    std::cout << "Running size class boundary test..." << std::endl;

    // 三段映射总类数固定为 72，是本轮重构的核心约束之一。
    assert(SizeClass::kNumClasses == 72);

    // roundUp 边界。
    assert(SizeClass::roundUp(1) == 8);
    assert(SizeClass::roundUp(8) == 8);
    assert(SizeClass::roundUp(9) == 16);
    assert(SizeClass::roundUp(128) == 128);
    assert(SizeClass::roundUp(129) == 160);
    assert(SizeClass::roundUp(1024) == 1024);
    assert(SizeClass::roundUp(1025) == 1280);
    assert(SizeClass::roundUp(8192) == 8192);

    // getIndex <-> classSize 互逆，保证“按大小映射索引”和“按索引反查大小”一致。
    for (size_t i = 0; i < SizeClass::kNumClasses; ++i)
    {
        const size_t cls = SizeClass::classSize(i);
        assert(cls > 0);
        assert(cls <= kThreadCacheMaxBytes);
        assert(SizeClass::roundUp(cls) == cls);
        assert(SizeClass::getIndex(cls) == i);
        assert(SizeClass::getIndex(cls - 1) == i);
    }

    // 超出 ThreadCache 范围时必须返回哨兵索引，避免越界访问小对象 size class 数组。
    assert(SizeClass::classSize(SizeClass::kNumClasses) == 0);
    assert(SizeClass::getIndex(kThreadCacheMaxBytes + 1) == SizeClass::kNumClasses);
    assert(!SizeClass::useThreadCache(kThreadCacheMaxBytes + 1));
    assert(SizeClass::useThreadCache(kThreadCacheMaxBytes));

    std::cout << "Size class boundary test passed!" << std::endl;
}

void testThreadCacheRouting()
{
    std::cout << "Running ThreadCache routing test..." << std::endl;

    Metrics::getInstance().reset();
    {
        void* ptr = MemoryPool::allocate(kThreadCacheMaxBytes);
        assert(ptr != nullptr);
        MemoryPool::deallocate(ptr, kThreadCacheMaxBytes);
    }
    const MetricsSnapshot small = Metrics::getInstance().snapshot();
    // <= 8KB 应走 ThreadCache/CentralCache 路径，因此两级命中/未命中计数都应增长。
    assert((small.threadHit + small.threadMiss) > 0);
    assert((small.centralHit + small.centralMiss) > 0);

    Metrics::getInstance().reset();
    {
        const size_t largeSize = kThreadCacheMaxBytes + 1;
        void* ptr = MemoryPool::allocate(largeSize);
        assert(ptr != nullptr);
        MemoryPool::deallocate(ptr, largeSize);
    }
    const MetricsSnapshot large = Metrics::getInstance().snapshot();
    // > 8KB 应绕过 ThreadCache/CentralCache 直达页层，因此两级计数应保持 0。
    assert(large.threadHit == 0 && large.threadMiss == 0);
    assert(large.centralHit == 0 && large.centralMiss == 0);

    std::cout << "ThreadCache routing test passed!" << std::endl;
}

// 基础分配测试
void testBasicAllocation() 
{
    std::cout << "Running basic allocation test..." << std::endl;
    
    // 测试小内存分配
    void* ptr1 = MemoryPool::allocate(8);
    assert(ptr1 != nullptr);
    MemoryPool::deallocate(ptr1, 8);

    // 测试中等大小内存分配
    void* ptr2 = MemoryPool::allocate(1024);
    assert(ptr2 != nullptr);
    MemoryPool::deallocate(ptr2, 1024);

    // 测试大内存分配（超过 MAX_BYTES）
    void* ptr3 = MemoryPool::allocate(1024 * 1024);
    assert(ptr3 != nullptr);
    MemoryPool::deallocate(ptr3, 1024 * 1024);

    std::cout << "Basic allocation test passed!" << std::endl;
}

// 内存写入测试
void testMemoryWriting() 
{
    std::cout << "Running memory writing test..." << std::endl;

    // 分配并写入数据
    const size_t size = 128;
    char* ptr = static_cast<char*>(MemoryPool::allocate(size));
    assert(ptr != nullptr);

    // 写入数据
    for (size_t i = 0; i < size; ++i) 
    {
        ptr[i] = static_cast<char>(i % 256);
    }

    // 验证数据
    for (size_t i = 0; i < size; ++i) 
    {
        assert(ptr[i] == static_cast<char>(i % 256));
    }

    MemoryPool::deallocate(ptr, size);
    std::cout << "Memory writing test passed!" << std::endl;
}

// 多线程测试
void testMultiThreading() 
{
    std::cout << "Running multi-threading test..." << std::endl;

    constexpr int ALLOCS_PER_THREAD = 2000;
    std::vector<int> threadCounts = {4, 8, 16};
    const unsigned hw = std::thread::hardware_concurrency();
    if (hw > 0)
    {
        threadCounts.push_back(static_cast<int>(std::min<unsigned>(hw * 2, 32)));
    }
    std::sort(threadCounts.begin(), threadCounts.end());
    threadCounts.erase(std::unique(threadCounts.begin(), threadCounts.end()), threadCounts.end());

    for (int numThreads : threadCounts)
    {
        std::cout << "  concurrency=" << numThreads
                  << ", allocs_per_thread=" << ALLOCS_PER_THREAD << std::endl;
        std::atomic<bool> has_error{false};

        auto threadFunc = [&has_error, numThreads](int threadId)
        {
            try
            {
                std::mt19937 gen(static_cast<std::mt19937::result_type>(
                    20260426U + static_cast<unsigned>(numThreads) * 1009U
                    + static_cast<unsigned>(threadId) * 1315423911U));
                std::uniform_int_distribution<int> sizeDis(1, 1024);
                std::uniform_int_distribution<int> releaseDis(0, 99);
                std::vector<std::pair<void*, size_t>> allocations;
                allocations.reserve(ALLOCS_PER_THREAD);

                for (int i = 0; i < ALLOCS_PER_THREAD && !has_error; ++i)
                {
                    size_t size = static_cast<size_t>(sizeDis(gen)) * 8;
                    void* ptr = MemoryPool::allocate(size);

                    if (!ptr)
                    {
                        std::cerr << "Allocation failed for size: " << size << std::endl;
                        has_error = true;
                        break;
                    }

                    allocations.push_back({ptr, size});

                    if (!allocations.empty() && releaseDis(gen) < 50)
                    {
                        std::uniform_int_distribution<size_t> indexDis(0, allocations.size() - 1);
                        const size_t index = indexDis(gen);
                        MemoryPool::deallocate(allocations[index].first, allocations[index].second);
                        allocations[index] = allocations.back();
                        allocations.pop_back();
                    }
                }

                for (const auto& alloc : allocations)
                {
                    MemoryPool::deallocate(alloc.first, alloc.second);
                }
            }
            catch (const std::exception& e)
            {
                std::cerr << "Thread exception: " << e.what() << std::endl;
                has_error = true;
            }
        };

        std::vector<std::thread> threads;
        for (int i = 0; i < numThreads; ++i)
        {
            threads.emplace_back(threadFunc, i);
        }

        for (auto& thread : threads)
        {
            thread.join();
        }

        assert(!has_error);
    }

    std::cout << "Multi-threading test passed!" << std::endl;
}

// 边界测试
void testEdgeCases() 
{
    std::cout << "Running edge cases test..." << std::endl;
    
    // 测试 0 大小分配。
    void* ptr1 = MemoryPool::allocate(0);
    assert(ptr1 != nullptr);
    MemoryPool::deallocate(ptr1, 0);
    
    // 测试最小对齐大小
    void* ptr2 = MemoryPool::allocate(1);
    assert(ptr2 != nullptr);
    assert((reinterpret_cast<uintptr_t>(ptr2) & (ALIGNMENT - 1)) == 0);
    MemoryPool::deallocate(ptr2, 1);
    
    // 测试最大大小边界
    void* ptr3 = MemoryPool::allocate(MAX_BYTES);
    assert(ptr3 != nullptr);
    MemoryPool::deallocate(ptr3, MAX_BYTES);
    
    // 测试超过最大大小
    void* ptr4 = MemoryPool::allocate(MAX_BYTES + 1);
    assert(ptr4 != nullptr);
    MemoryPool::deallocate(ptr4, MAX_BYTES + 1);
    
    std::cout << "Edge cases test passed!" << std::endl;
}

// 压力测试
void testStress() 
{
    std::cout << "Running stress test..." << std::endl;

    const int NUM_ITERATIONS = 10000;
    std::vector<std::pair<void*, size_t>> allocations;
    allocations.reserve(NUM_ITERATIONS);

    for (int i = 0; i < NUM_ITERATIONS; ++i) 
    {
        size_t size = (rand() % 1024 + 1) * 8;
        void* ptr = MemoryPool::allocate(size);
        assert(ptr != nullptr);
        allocations.push_back({ptr, size});
    }

    // 随机顺序释放
    std::random_device rd;
    std::mt19937 g(rd());
    std::shuffle(allocations.begin(), allocations.end(), g);
    for (const auto& alloc : allocations) 
    {
        MemoryPool::deallocate(alloc.first, alloc.second);
    }

    std::cout << "Stress test passed!" << std::endl;
}

int main() 
{
    try 
    {
        std::cout << "Starting memory pool tests..." << std::endl;
        Metrics::getInstance().reset();

        testPageCacheBidirectionalMerge();
        testPageCacheDelayedReclaim();

        // 将页层专项测试与常规内存池测试分段统计，便于观察业务路径指标。
        Metrics::getInstance().reset();

        testSizeClassBoundaries();
        testThreadCacheRouting();
        testBasicAllocation();
        testMemoryWriting();
        testMultiThreading();
        testEdgeCases();
        testStress();

        printMetricsSummary("Allocator Metrics (Unit Test)");
        std::cout << "All tests passed successfully!" << std::endl;
        return 0;
    }
    catch (const std::exception& e) 
    {
        std::cerr << "Test failed with exception: " << e.what() << std::endl;
        return 1;
    }
}
