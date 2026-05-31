#include "../include/CentralCache.h"
#include "../include/Metrics.h"
#include "../include/PageCache.h"
#include <algorithm>
#include <cstdint>
#include <thread>

namespace Hosea_memoryPool
{

// 每次从 PageCache 获取的 span 大小（以页为单位）。
static constexpr size_t SPAN_PAGES = 8;

CentralCache::CentralCache()
{
    for (auto& ptr : centralFreeList_)
    {
        ptr.store(nullptr, std::memory_order_relaxed);
    }
    for (auto& lock : locks_)
    {
        lock.clear();
    }
}

bool CentralCache::isPtrInSpan(const SpanInfo* span, void* ptr) const
{
    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(span->spanStart);
    const uintptr_t end = begin + span->spanBytes;
    return addr >= begin && addr < end;
}

CentralCache::SpanInfo* CentralCache::findSpanByPtrLocked(void* ptr)
{
    // spanMap_ 按 span 起始地址有序；upper_bound(ptr) 回退一位即可得到“起始地址 <= ptr”的候选 span。
    auto it = spanMap_.upper_bound(ptr);
    if (it == spanMap_.begin())
    {
        return nullptr;
    }

    --it;
    SpanInfo* span = it->second;
    if (!span)
    {
        return nullptr;
    }
    return isPtrInSpan(span, ptr) ? span : nullptr;
}

std::vector<CentralCache::SpanInfo*> CentralCache::collectReleasableSpansLocked(size_t index) const
{
    std::vector<SpanInfo*> releasable;
    for (const auto& [_, span] : spanMap_)
    {
        if (!span || span->index != index)
        {
            continue;
        }
        // 只有当该 span 的所有块都回到 CentralCache 时，才可以整 span 归还到 PageCache。
        if (span->totalBlocks > 0 && span->freeBlocksInCentral == span->totalBlocks)
        {
            releasable.push_back(span);
        }
    }
    return releasable;
}

void* CentralCache::fetchRange(size_t index, size_t &batchNum)
{
    // 索引检查：CentralCache 只服务小对象 size class。
    if (index >= SizeClass::kNumClasses || batchNum == 0) 
        return nullptr;

    // 用自旋锁保护当前 size class 的中心链表。
    size_t spinCount = 0;
    while (locks_[index].test_and_set(std::memory_order_acquire))
    {
        ++spinCount;
        std::this_thread::yield(); // 主动让出执行机会，避免纯忙等过度消耗 CPU
    }
    Metrics::getInstance().recordCentralLockSpins(spinCount);

    void* result = nullptr;
    try 
    {
        // 尝试从 CentralCache 获取内存块。
        result = centralFreeList_[index].load(std::memory_order_relaxed);

        if (!result)
        {
            Metrics::getInstance().recordCentralMiss();
            // 如果 CentralCache 为空，则从 PageCache 获取新的内存块。
            const size_t size = SizeClass::classSize(index);
            if (size == 0)
            {
                locks_[index].clear(std::memory_order_release);
                return nullptr;
            }
            size_t spanPages = 0;
            result = fetchFromPageCache(size, spanPages);

            if (!result)
            {
                locks_[index].clear(std::memory_order_release);
                return nullptr;
            }

            const size_t spanBytes = spanPages * PageCache::PAGE_SIZE;
            // 将从 PageCache 获取的 span 切分成小块。
            char* start = static_cast<char*>(result);
            const size_t totalBlocks = spanBytes / size;
            if (totalBlocks == 0)
            {
                locks_[index].clear(std::memory_order_release);
                return nullptr;
            }

            // 本次先满足 ThreadCache 请求，其余块挂回 centralFreeList_[index] 等待后续复用。
            const size_t allocBlocks = std::min(batchNum, totalBlocks);
            batchNum = allocBlocks;
            
            // 构建返回给 ThreadCache 的内存块链表。
            if (allocBlocks > 1) 
            {  
                // 确保至少有两个块才需要串成链表。
                for (size_t i = 1; i < allocBlocks; ++i) 
                {
                    void* current = start + (i - 1) * size;
                    void* next = start + i * size;
                    *reinterpret_cast<void**>(current) = next;
                }
                *reinterpret_cast<void**>(start + (allocBlocks - 1) * size) = nullptr;
            }

            const size_t remainBlocks = totalBlocks - allocBlocks;
            // 构建保留在 CentralCache 的链表。
            if (remainBlocks > 0)
            {
                void* remainStart = start + allocBlocks * size;
                for (size_t i = 1; i < remainBlocks; ++i)
                {
                    void* current = static_cast<char*>(remainStart) + (i - 1) * size;
                    void* next = static_cast<char*>(remainStart) + i * size;
                    *reinterpret_cast<void**>(current) = next;
                }
                *reinterpret_cast<void**>(static_cast<char*>(remainStart) + (remainBlocks - 1) * size) = nullptr;

                centralFreeList_[index].store(remainStart, std::memory_order_release);
            }

            auto* span = new SpanInfo{};
            span->spanStart = result;
            span->spanPages = spanPages;
            span->spanBytes = spanBytes;
            span->blockSize = size;
            span->totalBlocks = totalBlocks;
            // freeBlocksInCentral 只统计“仍在 CentralCache 链表”的块，不含借给 ThreadCache 的块。
            span->freeBlocksInCentral = remainBlocks;
            span->index = index;

            std::lock_guard<std::mutex> guard(spanMutex_);
            spanMap_[span->spanStart] = span;
        } 
        else // 如果 CentralCache 有 index 对应 size class 的内存块
        {
            Metrics::getInstance().recordCentralHit();
            // 从现有链表中获取指定数量的块。
            void* current = result;
            void* prev = nullptr;
            size_t count = 0;

            std::lock_guard<std::mutex> guard(spanMutex_);
            while (current && count < batchNum)
            {
                if (SpanInfo* span = findSpanByPtrLocked(current))
                {
                    // 从 CentralCache 链表拿走块，需要同步减少该 span 在 CentralCache 中的空闲块计数。
                    if (span->freeBlocksInCentral > 0)
                    {
                        --span->freeBlocksInCentral;
                    }
                }
                prev = current;
                current = *reinterpret_cast<void**>(current);
                count++;
            }
            batchNum = count;
            if (prev) // 当 centralFreeList_[index] 链表上的块数大于 batchNum 时，需要截断返回链表。
            {
                *reinterpret_cast<void**>(prev) = nullptr;
            }

            centralFreeList_[index].store(current, std::memory_order_release);
        }
    }
    catch (...) 
    {
        locks_[index].clear(std::memory_order_release);
        throw;
    }

    // 释放锁。
    locks_[index].clear(std::memory_order_release);
    return result;
}

void CentralCache::returnRange(void* start, size_t count, size_t index)
{
    // 索引检查：CentralCache 只服务小对象 size class。
    if (!start || count == 0 || index >= SizeClass::kNumClasses) 
        return;

    size_t spinCount = 0;
    while (locks_[index].test_and_set(std::memory_order_acquire))
    {
        ++spinCount;
        std::this_thread::yield();
    }
    Metrics::getInstance().recordCentralLockSpins(spinCount);

    std::vector<SpanInfo*> releasableSpans;
    try
    {
        // 找到要归还链表的最后一个节点，并按 count 做保护性截断。
        void* end = start;
        size_t actualCount = 0;
        {
            std::lock_guard<std::mutex> guard(spanMutex_);
            void* node = start;
            while (node && actualCount < count)
            {
                if (SpanInfo* span = findSpanByPtrLocked(node))
                {
                    // 块归还到 CentralCache 链表，计数回补（上限为 totalBlocks）。
                    span->freeBlocksInCentral = std::min(span->freeBlocksInCentral + 1, span->totalBlocks);
                }
                end = node;
                node = *reinterpret_cast<void**>(node);
                ++actualCount;
            }
        }
        *reinterpret_cast<void**>(end) = nullptr;

        // 将归还的链表连接到 CentralCache 链表头部。
        void* current = centralFreeList_[index].load(std::memory_order_relaxed);
        *reinterpret_cast<void**>(end) = current;  // 将原链表头接到归还链表尾部
        centralFreeList_[index].store(start, std::memory_order_release);  // 将归还链表头设为新的链表头

        std::lock_guard<std::mutex> guard(spanMutex_);
        releasableSpans = collectReleasableSpansLocked(index);
        if (!releasableSpans.empty())
        {
            auto belongsToReleasable = [&](void* ptr) -> bool
            {
                for (const SpanInfo* span : releasableSpans)
                {
                    if (isPtrInSpan(span, ptr))
                    {
                        return true;
                    }
                }
                return false;
            };

            void* node = centralFreeList_[index].load(std::memory_order_relaxed);
            void* keptHead = nullptr;
            void* keptTail = nullptr;
            while (node)
            {
                void* next = *reinterpret_cast<void**>(node);
                if (!belongsToReleasable(node))
                {
                    if (!keptHead)
                    {
                        keptHead = node;
                    }
                    else
                    {
                        *reinterpret_cast<void**>(keptTail) = node;
                    }
                    keptTail = node;
                }
                node = next;
            }
            // 将“可整 span 归还”的节点从 CentralCache 链表剔除，避免后续访问悬空地址。
            if (keptTail)
            {
                *reinterpret_cast<void**>(keptTail) = nullptr;
            }
            centralFreeList_[index].store(keptHead, std::memory_order_release);

            for (SpanInfo* span : releasableSpans)
            {
                spanMap_.erase(span->spanStart);
            }
        }
    }
    catch (...) 
    {
        locks_[index].clear(std::memory_order_release);
        throw;
    }

    locks_[index].clear(std::memory_order_release);

    // 脱离 CentralCache 锁后再归还给 PageCache，缩短临界区。
    for (SpanInfo* span : releasableSpans)
    {
        Metrics::getInstance().recordSpanReturnToPage();
        PageCache::getInstance().deallocateSpan(span->spanStart, span->spanPages);
        delete span;
    }
}

void* CentralCache::fetchFromPageCache(size_t size, size_t& spanPages)
{   
    // 1. 计算实际需要的页数。
    const size_t numPages = (size + PageCache::PAGE_SIZE - 1) / PageCache::PAGE_SIZE;

    // 2. 根据大小决定分配策略。
    if (size <= SPAN_PAGES * PageCache::PAGE_SIZE) 
    {
        // 小对象 size class 统一使用固定 8 页 span，提升切分后批量复用效率并减少页级碎片。
        spanPages = SPAN_PAGES;
        return PageCache::getInstance().allocateSpan(spanPages);
    } 
    else 
    {
        // 大于 32KB 的请求，按实际需求分配。
        spanPages = numPages;
        return PageCache::getInstance().allocateSpan(spanPages);
    }
}

} // 命名空间 Hosea_memoryPool 结束
