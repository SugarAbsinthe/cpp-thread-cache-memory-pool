#include "../include/MemoryPool.h"
#include "../include/Metrics.h"
#include <iostream>
#include <vector>
#include <chrono>
#include <random>
#include <iomanip>
#include <thread>
#include <string>
#include <cstdlib>
#include <cstdint>
#include <algorithm>

using namespace Hosea_memoryPool;
using namespace std::chrono;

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

// 计时器类
class Timer 
{
    high_resolution_clock::time_point start;
public:
    Timer() : start(high_resolution_clock::now()) {}
    
    double elapsed() 
    {
        auto end = high_resolution_clock::now();
        return duration_cast<microseconds>(end - start).count() / 1000.0; // 转换为毫秒
    }
};

// 性能测试类
class PerformanceTest 
{
private:
    // 测试统计信息
    struct TestStats 
    {
        double memPoolTime{0.0};
        double systemTime{0.0};
        size_t totalAllocs{0};
        size_t totalBytes{0};
    };

public:
    // 1. 系统预热
    static void warmup() 
    {
        std::cout << "Warming up memory systems...\n";
        // 使用 pair 存储指针和对应大小。
        std::vector<std::pair<void*, size_t>> warmupPtrs;
        
        // 预热内存池
        for (int i = 0; i < 1000; ++i) 
        {
            for (size_t size : {32, 64, 128, 256, 512}) {
                void* p = MemoryPool::allocate(size);
                warmupPtrs.emplace_back(p, size);  // 存储指针和对应大小
            }
        }
        
        // 释放预热内存
        for (const auto& [ptr, size] : warmupPtrs) 
        {
            MemoryPool::deallocate(ptr, size);  // 使用实际分配大小释放
        }
        
        std::cout << "Warmup complete.\n\n";
    }

    // 2. 小对象分配测试
    static void testSmallAllocation() 
    {
        constexpr size_t NUM_ALLOCS = 100000;
        constexpr size_t SMALL_SIZE = 32;
        
        std::cout << "\nTesting small allocations (" << NUM_ALLOCS << " allocations of " 
                  << SMALL_SIZE << " bytes):" << std::endl;
        
        // 测试内存池
        {
            Timer t;
            std::vector<void*> ptrs;
            ptrs.reserve(NUM_ALLOCS);
            
            for (size_t i = 0; i < NUM_ALLOCS; ++i) 
            {
                ptrs.push_back(MemoryPool::allocate(SMALL_SIZE));
                
                // 模拟真实使用：部分立即释放
                if (i % 4 == 0) 
                {
                    MemoryPool::deallocate(ptrs.back(), SMALL_SIZE);
                    ptrs.pop_back();
                }
            }
            
            for (void* ptr : ptrs) 
            {
                MemoryPool::deallocate(ptr, SMALL_SIZE);
            }
            
            std::cout << "Memory Pool: " << std::fixed << std::setprecision(3) 
                      << t.elapsed() << " ms" << std::endl;
        }
        
        // 测试 new/delete
        {
            Timer t;
            std::vector<void*> ptrs;
            ptrs.reserve(NUM_ALLOCS);
            
            for (size_t i = 0; i < NUM_ALLOCS; ++i) 
            {
                ptrs.push_back(new char[SMALL_SIZE]);
                
                if (i % 4 == 0) 
                {
                    delete[] static_cast<char*>(ptrs.back());
                    ptrs.pop_back();
                }
            }
            
            for (void* ptr : ptrs) 
            {
                delete[] static_cast<char*>(ptr);
            }
            
            std::cout << "New/Delete: " << std::fixed << std::setprecision(3) 
                      << t.elapsed() << " ms" << std::endl;
        }
    }
    
    // 3. 多线程测试
    static void testMultiThreaded(size_t numThreads, size_t allocsPerThread, uint64_t seed) 
    {
        constexpr size_t MAX_SIZE = 256;
        
        std::cout << "\nTesting multi-threaded allocations (" << numThreads 
                  << " threads, " << allocsPerThread << " allocations each):" 
                  << std::endl;
        
        auto threadFunc = [allocsPerThread, seed](bool useMemPool, size_t threadId) 
        {
            // 每个线程使用“全局随机种子 + 线程偏移”生成独立且可复现的随机序列。
            const auto threadSeed = static_cast<std::mt19937::result_type>(
                seed + static_cast<uint64_t>(threadId) * 1315423911ULL);
            std::mt19937 gen(threadSeed);
            std::uniform_int_distribution<> sizeDis(8, MAX_SIZE);
            std::uniform_int_distribution<> releaseDis(0, 99);
            std::vector<std::pair<void*, size_t>> ptrs;
            ptrs.reserve(allocsPerThread);
            
            for (size_t i = 0; i < allocsPerThread; ++i) 
            {
                size_t size = static_cast<size_t>(sizeDis(gen));
                void* ptr = useMemPool ? MemoryPool::allocate(size) 
                                     : new char[size];
                ptrs.push_back({ptr, size});
                
                // 随机释放一些内存
                if (!ptrs.empty() && releaseDis(gen) < 75) 
                {  // 75% 的概率释放
                    std::uniform_int_distribution<size_t> indexDis(0, ptrs.size() - 1);
                    size_t index = indexDis(gen);
                    if (useMemPool) {
                        MemoryPool::deallocate(ptrs[index].first, ptrs[index].second);
                    } else {
                        delete[] static_cast<char*>(ptrs[index].first);
                    }
                    ptrs[index] = ptrs.back();
                    ptrs.pop_back();
                }
            }
            
            // 清理剩余内存
            for (const auto& [ptr, size] : ptrs) 
            {
                if (useMemPool) 
                {
                    MemoryPool::deallocate(ptr, size);
                } 
                else 
                {
                    delete[] static_cast<char*>(ptr);
                }
            }
        };
        
        // 测试内存池
        {
            Timer t;
            std::vector<std::thread> threads;
            
            for (size_t i = 0; i < numThreads; ++i) 
            {
                threads.emplace_back(threadFunc, true, i);
            }
            
            for (auto& thread : threads) 
            {
                thread.join();
            }
            
            std::cout << "Memory Pool: " << std::fixed << std::setprecision(3) 
                      << t.elapsed() << " ms" << std::endl;
        }
        
        // 测试 new/delete
        {
            Timer t;
            std::vector<std::thread> threads;
            
            for (size_t i = 0; i < numThreads; ++i) 
            {
                threads.emplace_back(threadFunc, false, i);
            }
            
            for (auto& thread : threads) 
            {
                thread.join();
            }
            
            std::cout << "New/Delete: " << std::fixed << std::setprecision(3) 
                      << t.elapsed() << " ms" << std::endl;
        }
    }

    // 4. 多线程扩展性测试：覆盖从低并发到过订阅并发的线程数矩阵。
    static void testHighConcurrencySweep(size_t configuredThreads,
                                         size_t allocsPerThread,
                                         uint64_t seed)
    {
        std::vector<size_t> threadCounts = {1, 2, 4, 8, 16, 32, configuredThreads};
        const unsigned hw = std::thread::hardware_concurrency();
        if (hw > 0)
        {
            threadCounts.push_back(static_cast<size_t>(std::min<unsigned>(hw, 64)));
            threadCounts.push_back(static_cast<size_t>(std::min<unsigned>(hw * 2, 64)));
        }

        std::sort(threadCounts.begin(), threadCounts.end());
        threadCounts.erase(std::unique(threadCounts.begin(), threadCounts.end()), threadCounts.end());

        const size_t sweepAllocsPerThread =
            std::max(size_t(5000), std::min(allocsPerThread, size_t(15000)));

        std::cout << "\nTesting high-concurrency sweep"
                  << " (allocs_per_thread=" << sweepAllocsPerThread
                  << ", requested_threads=" << configuredThreads
                  << ", hw_threads=" << hw << "):" << std::endl;

        for (size_t threads : threadCounts)
        {
            testMultiThreaded(threads, sweepAllocsPerThread, seed + threads * 1009ULL);
        }
    }
    
    // 5. 混合大小测试
    static void testMixedSizes(uint64_t seed) 
    {
        constexpr size_t NUM_ALLOCS = 50000;
        const size_t SIZES[] = {16, 32, 64, 128, 256, 512, 1024, 2048};
        std::vector<size_t> requestSizes;
        requestSizes.reserve(NUM_ALLOCS);
        // 预生成固定请求序列，确保 MemoryPool 与 new/delete 面对同一批尺寸请求。
        std::mt19937 gen(static_cast<std::mt19937::result_type>(seed));
        std::uniform_int_distribution<size_t> idxDist(0, 7);
        for (size_t i = 0; i < NUM_ALLOCS; ++i)
        {
            requestSizes.push_back(SIZES[idxDist(gen)]);
        }
        
        std::cout << "\nTesting mixed size allocations (" << NUM_ALLOCS 
                  << " allocations):" << std::endl;
        
        // 测试内存池
        {
            Timer t;
            std::vector<std::pair<void*, size_t>> ptrs;
            ptrs.reserve(NUM_ALLOCS);
            
            for (size_t i = 0; i < NUM_ALLOCS; ++i) 
            {
                size_t size = requestSizes[i];
                void* p = MemoryPool::allocate(size);
                ptrs.emplace_back(p, size);
                
                // 批量释放
                if (i % 100 == 0 && !ptrs.empty()) 
                {
                    size_t releaseCount = std::min(ptrs.size(), size_t(20));
                    for (size_t j = 0; j < releaseCount; ++j) 
                    {
                        MemoryPool::deallocate(ptrs.back().first, ptrs.back().second);
                        ptrs.pop_back();
                    }
                }
            }
            
            for (const auto& [ptr, size] : ptrs) 
            {
                MemoryPool::deallocate(ptr, size);
            }
            
            std::cout << "Memory Pool: " << std::fixed << std::setprecision(3) 
                      << t.elapsed() << " ms" << std::endl;
        }
        
        // 测试 new/delete
        {
            Timer t;
            std::vector<std::pair<void*, size_t>> ptrs;
            ptrs.reserve(NUM_ALLOCS);
            
            for (size_t i = 0; i < NUM_ALLOCS; ++i) 
            {
                size_t size = requestSizes[i];
                void* p = new char[size];
                ptrs.emplace_back(p, size);
                
                if (i % 100 == 0 && !ptrs.empty()) 
                {
                    size_t releaseCount = std::min(ptrs.size(), size_t(20));
                    for (size_t j = 0; j < releaseCount; ++j) 
                    {
                        delete[] static_cast<char*>(ptrs.back().first);
                        ptrs.pop_back();
                    }
                }
            }
            
            for (const auto& [ptr, size] : ptrs) 
            {
                delete[] static_cast<char*>(ptr);
            }
            
            std::cout << "New/Delete: " << std::fixed << std::setprecision(3) 
                      << t.elapsed() << " ms" << std::endl;
        }
    }
};

int main(int argc, char* argv[]) 
{
    std::cout << "Starting performance tests..." << std::endl;

    size_t numThreads = 4;
    size_t allocsPerThread = 25000;
    // 默认随机种子固定，便于跨版本做稳定对比；也支持命令行参数覆写。
    uint64_t seed = 20260411ULL;
    if (argc >= 2)
    {
        numThreads = static_cast<size_t>(std::strtoull(argv[1], nullptr, 10));
    }
    if (argc >= 3)
    {
        allocsPerThread = static_cast<size_t>(std::strtoull(argv[2], nullptr, 10));
    }
    if (argc >= 4)
    {
        seed = static_cast<uint64_t>(std::strtoull(argv[3], nullptr, 10));
    }
    if (numThreads == 0)
    {
        numThreads = 1;
    }
    if (allocsPerThread == 0)
    {
        allocsPerThread = 1;
    }
    std::cout << "Config: threads=" << numThreads
              << ", allocs_per_thread=" << allocsPerThread
              << ", seed=" << seed << std::endl;
    
    // 预热系统
    PerformanceTest::warmup();

    // 排除预热数据，聚焦正式测试阶段的指标
    Metrics::getInstance().reset();
    
    // 运行测试
    PerformanceTest::testSmallAllocation();
    PerformanceTest::testHighConcurrencySweep(numThreads, allocsPerThread, seed);
    PerformanceTest::testMixedSizes(seed + 1);

    printMetricsSummary("Allocator Metrics (Performance Test)");
    
    return 0;
}
