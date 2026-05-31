#pragma once
#include "ThreadCache.h"

namespace Hosea_memoryPool
{

// 对外暴露的原始内存分配门面。
//
// 这个类刻意只提供一个类似 malloc 的小接口，把 ThreadCache/CentralCache/PageCache
// 层级隐藏在内部。调用者必须把 allocate() 时使用的大小原样传给 deallocate()，
// 因为当前原型不会在用户内存前保存每个对象的头部元数据。
class MemoryPool
{
public:
    // 分配原始存储空间。如果这块内存用于 C++ 对象，构造对象由调用者负责。
    static void* allocate(size_t size)
    {
        return ThreadCache::getInstance()->allocate(size);
    }

    // 将原始存储空间归还给内存池。传错大小可能让内存块进入错误的 size class，
    // 因此上层适配器需要保存正确大小。
    static void deallocate(void* ptr, size_t size)
    {
        ThreadCache::getInstance()->deallocate(ptr, size);
    }
};

} // 命名空间 Hosea_memoryPool 结束
