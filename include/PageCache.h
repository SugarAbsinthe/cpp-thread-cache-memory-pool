#pragma once
#include "Common.h"
#include <map>
#include <mutex>

namespace Hosea_memoryPool
{

// 页级 span 分配器。
//
// PageCache 是唯一直接和 OS 交互的层。它会复用空闲 span、切分过大的 span、
// 合并相邻空闲 span，并在缓存页超过水位线时通过 madvise(MADV_DONTNEED)
// 惰性归还冷页。
class PageCache
{
public:
    static const size_t PAGE_SIZE = 4096; // 4KB 页大小
    static constexpr size_t SCAVENGE_HIGH_WATERMARK_PAGES = 512;
    static constexpr size_t SCAVENGE_LOW_WATERMARK_PAGES = 128;
    static constexpr size_t SCAVENGE_MIN_SPAN_PAGES = 8;

    static PageCache& getInstance()
    {
        static PageCache instance;
        return instance;
    }

    // 分配指定页数的 span。
    void* allocateSpan(size_t numPages);

    // 释放 span。
    void deallocateSpan(void* ptr, size_t numPages);

private:
    PageCache() = default;

    struct Span
    {
        void*  pageAddr{nullptr};   // 页起始地址
        size_t numPages{0};         // 页数
        Span*  nextFree{nullptr};   // 空闲链表后继
        Span*  prevFree{nullptr};   // 空闲链表前驱
        bool   isFree{false};       // 是否位于 PageCache 空闲池
        bool   releasedToOS{false}; // 是否已通过 madvise 归还给内核
    };

    // 向系统申请内存。
    void* systemAlloc(size_t numPages);
    void linkFreeSpanLocked(Span* span);
    void unlinkFreeSpanLocked(Span* span);
    bool canMerge(const Span* left, const Span* right) const;
    void maybeScavengeLocked();

    // 按页数管理空闲 span，不同页数对应不同 Span 链表。
    std::map<size_t, Span*> freeSpans_;
    // 页起始地址到 span 的映射，用于回收。
    std::map<void*, Span*> spanMap_;
    // 当前已缓存但尚未归还 OS 的空闲页数。
    size_t cachedFreePages_{0};
    std::mutex mutex_;
};

} // 命名空间 Hosea_memoryPool 结束
