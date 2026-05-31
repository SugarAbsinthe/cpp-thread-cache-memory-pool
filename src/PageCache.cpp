#include "PageCache.h"
#include "Metrics.h"

#include <cstring>
#include <sys/mman.h>

namespace Hosea_memoryPool
{

void PageCache::linkFreeSpanLocked(Span* span)
{
    if (!span)
    {
        return;
    }

    // freeSpans_ 按页数分桶，每个桶维护一个双向链表；新空闲 span 头插，O(1)。
    span->isFree = true;
    span->prevFree = nullptr;

    Span*& head = freeSpans_[span->numPages];
    span->nextFree = head;
    if (head)
    {
        head->prevFree = span;
    }
    head = span;
}

void PageCache::unlinkFreeSpanLocked(Span* span)
{
    if (!span || !span->isFree)
    {
        return;
    }

    // 仅从“同页数桶”的双向链表中摘除节点，不改变 spanMap_ 索引。
    auto it = freeSpans_.find(span->numPages);
    if (it == freeSpans_.end())
    {
        return;
    }

    if (span->prevFree)
    {
        span->prevFree->nextFree = span->nextFree;
    }
    else
    {
        it->second = span->nextFree;
    }

    if (span->nextFree)
    {
        span->nextFree->prevFree = span->prevFree;
    }

    if (!it->second)
    {
        freeSpans_.erase(it);
    }

    span->nextFree = nullptr;
    span->prevFree = nullptr;
    span->isFree = false;
}

bool PageCache::canMerge(const Span* left, const Span* right) const
{
    if (!left || !right || left == right)
    {
        return false;
    }

    if (!left->isFree || !right->isFree)
    {
        return false;
    }

    // 只有物理上连续且都处于空闲态的 span 才能合并。
    void* leftEnd = static_cast<char*>(left->pageAddr) + left->numPages * PAGE_SIZE;
    return leftEnd == right->pageAddr;
}

void* PageCache::allocateSpan(size_t numPages)
{
    std::lock_guard<std::mutex> lock(mutex_);

    // lower_bound 表示“找第一个页数 >= 请求”的空闲桶，优先复用缓存 span。
    auto it = freeSpans_.lower_bound(numPages);
    if (it != freeSpans_.end())
    {
        Span* span = it->second;
        unlinkFreeSpanLocked(span);

        // 仅统计“仍驻留在用户态内存池中的空闲页”。
        // 已经通过 madvise 归还给内核的 span 不计入 cachedFreePages_。
        if (!span->releasedToOS)
        {
            cachedFreePages_ = (cachedFreePages_ >= span->numPages)
                ? (cachedFreePages_ - span->numPages)
                : 0;
        }

        if (span->numPages > numPages)
        {
            // 复用时可切分：前半段返回调用方，后半段回挂空闲桶。
            Span* remain = new Span;
            remain->pageAddr = static_cast<char*>(span->pageAddr) + numPages * PAGE_SIZE;
            remain->numPages = span->numPages - numPages;
            remain->isFree = true;
            // 切分后沿用原 span 的 released 状态，保持 cachedFreePages_ 语义一致。
            remain->releasedToOS = span->releasedToOS;

            spanMap_[remain->pageAddr] = remain;
            linkFreeSpanLocked(remain);

            if (!remain->releasedToOS)
            {
                cachedFreePages_ += remain->numPages;
            }

            span->numPages = numPages;
        }

        span->isFree = false;
        span->releasedToOS = false;
        span->nextFree = nullptr;
        span->prevFree = nullptr;
        return span->pageAddr;
    }

    void* memory = systemAlloc(numPages);
    if (!memory)
    {
        return nullptr;
    }

    Span* span = new Span;
    span->pageAddr = memory;
    span->numPages = numPages;
    spanMap_[memory] = span;
    return memory;
}

void PageCache::maybeScavengeLocked()
{
    // 高低水位形成回收滞后：超过高水位才回收，一直回收到低水位附近。
    if (cachedFreePages_ <= SCAVENGE_HIGH_WATERMARK_PAGES)
    {
        return;
    }

    Metrics::getInstance().recordScavengeCall();

    for (auto it = freeSpans_.rbegin();
         it != freeSpans_.rend() && cachedFreePages_ > SCAVENGE_LOW_WATERMARK_PAGES;
         ++it)
    {
        // 从大 span 开始回收，通常能更快降低页数并减少后续碎片。
        Span* span = it->second;
        while (span && cachedFreePages_ > SCAVENGE_LOW_WATERMARK_PAGES)
        {
            Span* next = span->nextFree;

            if (!span->releasedToOS && span->numPages >= SCAVENGE_MIN_SPAN_PAGES)
            {
                // MADV_DONTNEED 释放物理页，但保留虚拟地址映射，后续可无缝复用。
                if (madvise(span->pageAddr, span->numPages * PAGE_SIZE, MADV_DONTNEED) == 0)
                {
                    span->releasedToOS = true;
                    cachedFreePages_ = (cachedFreePages_ >= span->numPages)
                        ? (cachedFreePages_ - span->numPages)
                        : 0;

                    Metrics::getInstance().recordPagesMadvise(span->numPages);
                    Metrics::getInstance().recordPagesReleasedToOSDelayed(span->numPages);
                }
            }

            span = next;
        }
    }
}

void PageCache::deallocateSpan(void* ptr, size_t numPages)
{
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = spanMap_.find(ptr);
    if (it == spanMap_.end())
    {
        return;
    }

    Span* span = it->second;
    if (!span || span->isFree)
    {
        return;
    }

    // 页数以 spanMap_ 中的真实记录为准，外部传入 numPages 仅作接口兼容。
    (void)numPages;
    span->isFree = true;
    // span 重新进入空闲池后视为“可立即复用”，released 标记重置。
    span->releasedToOS = false;
    span->nextFree = nullptr;
    span->prevFree = nullptr;

    while (true)
    {
        bool merged = false;

        // 先尝试向右合并（当前 span 尾地址作为右邻居起点）。
        void* rightAddr = static_cast<char*>(span->pageAddr) + span->numPages * PAGE_SIZE;
        auto rightIt = spanMap_.find(rightAddr);
        if (rightIt != spanMap_.end())
        {
            Span* right = rightIt->second;
            if (canMerge(span, right))
            {
                unlinkFreeSpanLocked(right);
                if (!right->releasedToOS)
                {
                    cachedFreePages_ = (cachedFreePages_ >= right->numPages)
                        ? (cachedFreePages_ - right->numPages)
                        : 0;
                }

                span->numPages += right->numPages;
                spanMap_.erase(rightIt);
                delete right;

                Metrics::getInstance().recordSpanMerge();
                merged = true;
            }
        }

        // 再尝试向左合并；若成功，span 所有权转移到 left。
        auto currentIt = spanMap_.find(span->pageAddr);
        if (currentIt != spanMap_.end() && currentIt != spanMap_.begin())
        {
            auto leftIt = currentIt;
            --leftIt;
            Span* left = leftIt->second;
            if (canMerge(left, span))
            {
                unlinkFreeSpanLocked(left);
                if (!left->releasedToOS)
                {
                    cachedFreePages_ = (cachedFreePages_ >= left->numPages)
                        ? (cachedFreePages_ - left->numPages)
                        : 0;
                }

                left->numPages += span->numPages;
                spanMap_.erase(span->pageAddr);
                delete span;

                span = left;
                span->isFree = true;
                span->releasedToOS = false;
                span->nextFree = nullptr;
                span->prevFree = nullptr;

                Metrics::getInstance().recordSpanMerge();
                merged = true;
            }
        }

        if (!merged)
        {
            // 两侧都无法继续合并时退出，得到当前最大可合并 span。
            break;
        }
    }

    // 将最终合并结果回挂到空闲桶，并计入可缓存页数。
    linkFreeSpanLocked(span);
    if (!span->releasedToOS)
    {
        cachedFreePages_ += span->numPages;
    }
    // 释放路径尾部触发一次惰性回收检查。
    maybeScavengeLocked();
}

void* PageCache::systemAlloc(size_t numPages)
{
    size_t size = numPages * PAGE_SIZE;

    // 使用 mmap 分配内存。
    void* ptr = mmap(nullptr, size, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ptr == MAP_FAILED)
    {
        return nullptr;
    }

    // 主动清零，保证首次返回给上层时是干净页内容。
    memset(ptr, 0, size);
    Metrics::getInstance().recordSpanAllocFromOS();
    return ptr;
}

} // 命名空间 Hosea_memoryPool 结束
