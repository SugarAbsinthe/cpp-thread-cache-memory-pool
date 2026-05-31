#include "../include/ThreadCache.h"
#include "../include/CentralCache.h"
#include "../include/Metrics.h"
#include "../include/PageCache.h"
#include <algorithm>
#include <cstdlib>

namespace Hosea_memoryPool
{

void* ThreadCache::allocate(size_t size)
{
    // 处理 0 大小的分配请求。
    if (size == 0)
    {
        size = ALIGNMENT; // 至少分配一个对齐单元
    }
    
    if (size > MAX_BYTES)
    {
        // > MAX_BYTES：直接走系统分配，避免污染内存池层级。
        void* ptr = malloc(size);
        if (ptr)
        {
            Metrics::getInstance().recordAllocate(size);
        }
        return ptr;
    }

    // (8KB, MAX_BYTES]：绕过 ThreadCache/CentralCache，直接走页级分配。
    // 这样 ThreadCache 只缓存热点小对象，减少冷 size class 和本地元数据压力。
    if (!SizeClass::useThreadCache(size))
    {
        const size_t pages = (size + PageCache::PAGE_SIZE - 1) / PageCache::PAGE_SIZE;
        void* ptr = PageCache::getInstance().allocateSpan(pages);
        if (ptr)
        {
            Metrics::getInstance().recordAllocate(size);
        }
        return ptr;
    }

    // <= 8KB：小对象快路径，按 size class 走 ThreadCache -> CentralCache。
    const size_t index = SizeClass::getIndex(size);
    if (index >= SizeClass::kNumClasses)
    {
        return nullptr;
    }
    const size_t classBytes = SizeClass::classSize(index);

    // 检查线程本地自由链表。
    // 如果 freeList_[index] 不为空，说明该链表中有可用内存块。
    if (void* ptr = freeList_[index])
    {
        // 把链表头改成原头节点的下一个节点。
        // 空闲块开头保存 next 指针，因此这里可以直接读出后继地址。
        freeList_[index] = *reinterpret_cast<void**>(ptr); 
        // 从本地自由链表成功弹出一个块，计数减 1。
        if (freeListSize_[index] > 0)
        {
            freeListSize_[index]--;
        }
        Metrics::getInstance().recordThreadHit();
        Metrics::getInstance().recordAllocate(classBytes);
        return ptr;
    }

    // 如果线程本地自由链表为空，则从 CentralCache 获取一批内存。
    Metrics::getInstance().recordThreadMiss();
    void* ptr = fetchFromCentralCache(index);
    if (ptr)
    {
        Metrics::getInstance().recordAllocate(classBytes);
    }
    return ptr;
}

void ThreadCache::deallocate(void* ptr, size_t size)
{
    if (!ptr)
    {
        return;
    }

    if (size == 0)
    {
        size = ALIGNMENT;
    }

    if (size > MAX_BYTES)
    {
        free(ptr);
        Metrics::getInstance().recordDeallocate(size);
        return;
    }

    if (!SizeClass::useThreadCache(size))
    {
        const size_t pages = (size + PageCache::PAGE_SIZE - 1) / PageCache::PAGE_SIZE;
        PageCache::getInstance().deallocateSpan(ptr, pages);
        Metrics::getInstance().recordDeallocate(size);
        return;
    }

    const size_t index = SizeClass::getIndex(size);
    if (index >= SizeClass::kNumClasses)
    {
        return;
    }
    Metrics::getInstance().recordDeallocate(SizeClass::classSize(index));

    // 插入到线程本地自由链表。
    *reinterpret_cast<void**>(ptr) = freeList_[index];
    freeList_[index] = ptr;

    // 更新自由链表长度。
    freeListSize_[index]++; // 增加对应 size class 的自由链表长度

    // 判断是否需要将部分内存回收给 CentralCache。
    if (shouldReturnToCentralCache(index))
    {
        returnToCentralCache(index);
    }
}

// 判断是否需要将内存回收给 CentralCache。
bool ThreadCache::shouldReturnToCentralCache(size_t index)
{
    // 阈值按 size class 自适应：小对象更容易复用，允许保留更多本地块。
    return freeListSize_[index] > getMaxFreeListLength(index);
}

void* ThreadCache::fetchFromCentralCache(size_t index)
{
    const size_t size = SizeClass::classSize(index);
    if (size == 0)
    {
        return nullptr;
    }
    // 根据对象大小计算批量获取数量。
    size_t batchNum = getBatchNum(size);
    // 从 CentralCache 批量获取内存。
    void* start = CentralCache::getInstance().fetchRange(index, batchNum);
    if (!start) return nullptr;

    // result 立即返回给调用方，只有剩余块进入本地自由链表。
    if (batchNum > 0)
    {
        freeListSize_[index] += (batchNum - 1);
        Metrics::getInstance().recordBatchFetch(batchNum);
    }

    // 取一个返回，其余放入线程本地自由链表。
    void* result = start;
    if (batchNum > 1)
    {
        freeList_[index] = *reinterpret_cast<void**>(start);
    }
    
    return result;
}

void ThreadCache::returnToCentralCache(size_t index)
{
    if (index >= SizeClass::kNumClasses)
    {
        return;
    }

    const size_t maxLen = getMaxFreeListLength(index);
    const size_t batchNum = freeListSize_[index];
    if (batchNum <= maxLen)
    {
        return;
    }

    // 触发归还后不再按 1/4 保留，而是回落到目标长度。
    // 目标是降低“频繁触发-频繁归还”的抖动，稳定线程本地缓存水位。
    const size_t keepNum = std::max(size_t(1), maxLen / 2);
    size_t returnNum = batchNum - keepNum;
    if (returnNum == 0)
    {
        return;
    }

    void* start = freeList_[index];
    if (!start)
    {
        freeListSize_[index] = 0;
        return;
    }

    // 走到第 keepNum 个节点，把链表切成「保留段」+「归还段」。
    void* splitNode = start;
    size_t actualKeep = 1;
    for (; actualKeep < keepNum; ++actualKeep) 
    {
        void* next = *reinterpret_cast<void**>(splitNode);
        if (!next)
        {
            break;
        }
        splitNode = next;
    }

    if (actualKeep < keepNum)
    {
        freeListSize_[index] = actualKeep;
        return;
    }

    void* nextNode = *reinterpret_cast<void**>(splitNode);
    if (!nextNode)
    {
        freeListSize_[index] = actualKeep;
        return;
    }

    // 将要返回的部分和要保留的部分断开。
    *reinterpret_cast<void**>(splitNode) = nullptr;
    freeList_[index] = start;
    freeListSize_[index] = actualKeep;

    // 防御性修正：统计值和实际链表长度不一致时，以实际链表长度为准。
    if (batchNum < actualKeep)
    {
        return;
    }
    returnNum = batchNum - actualKeep;
    if (returnNum == 0)
    {
        return;
    }

    Metrics::getInstance().recordBatchReturn(returnNum);
    CentralCache::getInstance().returnRange(nextNode, returnNum, index);
}

size_t ThreadCache::getMaxFreeListLength(size_t index) const
{
    const size_t classBytes = SizeClass::classSize(index);
    if (classBytes == 0)
    {
        return 16;
    }

    if (classBytes <= 128)
    {
        // 高频小对象：允许更高本地驻留，减少 CentralCache 争用。
        return 256;
    }
    if (classBytes <= 1024)
    {
        return 128;
    }
    if (classBytes <= 4096)
    {
        return 32;
    }

    return 16;
}

// 计算批量获取内存块的数量。
size_t ThreadCache::getBatchNum(size_t size)
{
    // 以 8KB 为搬运预算，先得到原始批量，再按分段策略夹紧区间。
    // 这能兼顾小对象吞吐（批量大）和大对象内存占用（批量小）。
    constexpr size_t BATCH_BYTES = 8 * 1024;
    const size_t raw = std::max(size_t(1), BATCH_BYTES / std::max(size_t(1), size));

    if (size <= 128)
    {
        return std::clamp(raw, size_t(32), size_t(64));
    }
    if (size <= 1024)
    {
        return std::clamp(raw, size_t(8), size_t(32));
    }
    if (size <= kThreadCacheMaxBytes)
    {
        return std::clamp(raw, size_t(2), size_t(8));
    }

    return 1;
}

} // 命名空间 Hosea_memoryPool 结束
