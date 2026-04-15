#pragma once
#include "Common.h"

namespace Hosea_memoryPool 
{

// Per-thread small-object cache.
//
// The fast path is intentionally lock-free: each thread owns its local free
// lists and only touches CentralCache when a list is empty or grows too large.
class ThreadCache
{
public:
    static ThreadCache* getInstance()
    {
        static thread_local ThreadCache instance;
        return &instance;
    }

    void* allocate(size_t size);
    void deallocate(void* ptr, size_t size);
private:
    ThreadCache() = default;

    // Slow path: fetch a batch from CentralCache and keep the spare blocks
    // locally to amortize central lock acquisition.
    void* fetchFromCentralCache(size_t index);

    // Return excessive local free-list blocks to CentralCache so one thread
    // does not hoard memory that other threads could reuse.
    void returnToCentralCache(size_t index);

    // Batch size is derived from a byte budget and clamped by size range.
    size_t getBatchNum(size_t size);

    // Smaller objects are retained more aggressively because they are commonly
    // hotter and cheaper to keep per thread.
    size_t getMaxFreeListLength(size_t index) const;

    // Decide whether the local list has grown beyond its target waterline.
    bool shouldReturnToCentralCache(size_t index);
private:
    // One intrusive singly-linked free list per size class. Free blocks store
    // their next pointer in the first sizeof(void*) bytes.
    std::array<void*, SizeClass::kNumClasses> freeList_{};
    std::array<size_t, SizeClass::kNumClasses> freeListSize_{}; // 自由链表大小统计
};

} // namespace Hosea_memoryPool
