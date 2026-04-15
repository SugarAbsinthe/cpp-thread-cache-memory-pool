#pragma once
#include "Common.h"
#include <map>
#include <mutex>

namespace Hosea_memoryPool
{

// Page-level span allocator.
//
// PageCache is the only layer that talks to the OS. It reuses free spans,
// splits oversized spans, coalesces adjacent free spans, and lazily returns
// cold pages with madvise(MADV_DONTNEED) when cached pages exceed watermarks.
class PageCache
{
public:
    static const size_t PAGE_SIZE = 4096; // 4K页大小
    static constexpr size_t SCAVENGE_HIGH_WATERMARK_PAGES = 512;
    static constexpr size_t SCAVENGE_LOW_WATERMARK_PAGES = 128;
    static constexpr size_t SCAVENGE_MIN_SPAN_PAGES = 8;

    static PageCache& getInstance()
    {
        static PageCache instance;
        return instance;
    }

    // 分配指定页数的span
    void* allocateSpan(size_t numPages);

    // 释放span
    void deallocateSpan(void* ptr, size_t numPages);

private:
    PageCache() = default;

    struct Span
    {
        void*  pageAddr{nullptr}; // 页起始地址
        size_t numPages{0};       // 页数
        Span*  nextFree{nullptr}; // 空闲链表后继
        Span*  prevFree{nullptr}; // 空闲链表前驱
        bool   isFree{false};     // 是否在PageCache空闲池
        bool   releasedToOS{false}; // 是否已madvise归还给内核
    };

    // 向系统申请内存
    void* systemAlloc(size_t numPages);
    void linkFreeSpanLocked(Span* span);
    void unlinkFreeSpanLocked(Span* span);
    bool canMerge(const Span* left, const Span* right) const;
    void maybeScavengeLocked();

    // 按页数管理空闲span，不同页数对应不同Span链表
    std::map<size_t, Span*> freeSpans_;
    // 页号到span的映射，用于回收
    std::map<void*, Span*> spanMap_;
    // 当前已缓存但尚未归还OS的空闲页数
    size_t cachedFreePages_{0};
    std::mutex mutex_;
};

} // namespace Hosea_memoryPool
