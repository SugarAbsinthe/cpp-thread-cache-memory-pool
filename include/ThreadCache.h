#pragma once
#include "Common.h"

namespace Hosea_memoryPool 
{

// 每线程小对象缓存。
//
// 快路径刻意保持无锁：每个线程独占自己的本地自由链表，
// 只有链表为空或增长过大时才访问 CentralCache。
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

    // 慢路径：从 CentralCache 批量获取内存块，并把多余块留在本地，
    // 用来摊薄 CentralCache 加锁成本。
    void* fetchFromCentralCache(size_t index);

    // 将过多的本地自由链表块归还给 CentralCache，避免单个线程长期占有
    // 其他线程也可以复用的内存。
    void returnToCentralCache(size_t index);

    // 批量大小由字节预算推导，并按对象大小区间夹紧。
    size_t getBatchNum(size_t size);

    // 小对象通常更热且单线程保留成本更低，因此可以更积极地驻留在线程本地。
    size_t getMaxFreeListLength(size_t index) const;

    // 判断本地链表是否超过目标水位线。
    bool shouldReturnToCentralCache(size_t index);
private:
    // 每个 size class 对应一条侵入式单向自由链表。空闲块会把 next 指针
    // 存在开头的 sizeof(void*) 字节中。
    std::array<void*, SizeClass::kNumClasses> freeList_{};
    std::array<size_t, SizeClass::kNumClasses> freeListSize_{}; // 自由链表长度统计
};

} // 命名空间 Hosea_memoryPool 结束
