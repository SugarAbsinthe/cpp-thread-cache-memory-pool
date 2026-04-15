#pragma once
#include "Common.h"
#include <map>
#include <mutex>
#include <vector>

namespace Hosea_memoryPool
{

// Shared cache between per-thread caches and the page-level allocator.
//
// CentralCache owns size-class free lists and moves blocks in batches. It also
// tracks span ownership so a fully returned span can be safely released back to
// PageCache without leaving dangling nodes in central free lists.
class CentralCache
{
public:
    static CentralCache& getInstance()
    {
        static CentralCache instance;
        return instance;
    }

    void* fetchRange(size_t index, size_t& batchNum);
    void returnRange(void* start, size_t count, size_t index);

private:
    struct SpanInfo
    {
        void* spanStart{nullptr};      // span起始地址（来自PageCache）
        size_t spanPages{0};           // span页数
        size_t spanBytes{0};           // span总字节数
        size_t blockSize{0};           // 该span按当前size class切分后的块大小
        size_t totalBlocks{0};         // 该span可切分出的总块数
        size_t freeBlocksInCentral{0}; // 当前仍留在CentralCache链表中的空闲块数
        size_t index{0};               // 对应的size class索引
    };

    CentralCache();
    // 从页缓存获取内存，并返回实际页数
    void* fetchFromPageCache(size_t size, size_t& spanPages);
    SpanInfo* findSpanByPtrLocked(void* ptr);
    std::vector<SpanInfo*> collectReleasableSpansLocked(size_t index) const;
    bool isPtrInSpan(const SpanInfo* span, void* ptr) const;

private:
    // 中心缓存的自由链表
    std::array<std::atomic<void*>, SizeClass::kNumClasses> centralFreeList_{};

    // 用于同步的自旋锁
    std::array<std::atomic_flag, SizeClass::kNumClasses> locks_{};
    std::mutex spanMutex_;
    // key为span起始地址。配合upper_bound可按任意block地址反查其所属span。
    std::map<void*, SpanInfo*> spanMap_;
};

} // namespace Hosea_memoryPool
