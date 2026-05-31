#pragma once
#include "Common.h"
#include <map>
#include <mutex>
#include <vector>

namespace Hosea_memoryPool
{

// 每线程缓存和页级分配器之间的共享缓存层。
//
// CentralCache 持有各个 size class 的自由链表，并以批量方式搬运内存块。
// 它还跟踪 span 归属，确保完全归还的 span 可以安全释放回 PageCache，
// 不会在中心自由链表中留下悬空节点。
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
        void* spanStart{nullptr};      // span 起始地址（来自 PageCache）
        size_t spanPages{0};           // span 页数
        size_t spanBytes{0};           // span 总字节数
        size_t blockSize{0};           // 该 span 按当前 size class 切分后的块大小
        size_t totalBlocks{0};         // 该 span 可切分出的总块数
        size_t freeBlocksInCentral{0}; // 当前仍留在 CentralCache 链表中的空闲块数
        size_t index{0};               // 对应的 size class 索引
    };

    CentralCache();
    // 从 PageCache 获取内存，并返回实际页数。
    void* fetchFromPageCache(size_t size, size_t& spanPages);
    SpanInfo* findSpanByPtrLocked(void* ptr);
    std::vector<SpanInfo*> collectReleasableSpansLocked(size_t index) const;
    bool isPtrInSpan(const SpanInfo* span, void* ptr) const;

private:
    // CentralCache 的自由链表。
    std::array<std::atomic<void*>, SizeClass::kNumClasses> centralFreeList_{};

    // 用于同步的自旋锁。
    std::array<std::atomic_flag, SizeClass::kNumClasses> locks_{};
    std::mutex spanMutex_;
    // key 为 span 起始地址，配合 upper_bound 可按任意 block 地址反查所属 span。
    std::map<void*, SpanInfo*> spanMap_;
};

} // 命名空间 Hosea_memoryPool 结束
