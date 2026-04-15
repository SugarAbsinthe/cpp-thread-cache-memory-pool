#pragma once
#include "ThreadCache.h"

namespace Hosea_memoryPool
{

// Public raw-memory facade.
//
// This class intentionally exposes a small malloc-like API and hides the
// ThreadCache/CentralCache/PageCache hierarchy from callers. The caller must
// pass the same size to deallocate() that was used for allocate(), because this
// prototype does not store per-object headers in front of user memory.
class MemoryPool
{
public:
    // Allocate raw storage. Object construction is the caller's responsibility
    // if this memory is used for C++ objects.
    static void* allocate(size_t size)
    {
        return ThreadCache::getInstance()->allocate(size);
    }

    // Return raw storage to the pool. Passing an incorrect size can route the
    // block to a wrong size class, so higher-level adapters should preserve it.
    static void deallocate(void* ptr, size_t size)
    {
        ThreadCache::getInstance()->deallocate(ptr, size);
    }
};

} // namespace Hosea_memoryPool
