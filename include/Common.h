#pragma once
#include <cstddef>
#include <atomic>
#include <array>
#include <algorithm>

namespace Hosea_memoryPool 
{
// 全局分配策略：
// - <= 8KB：由 ThreadCache/CentralCache 的 size class 管理。
// - (8KB, 256KB]：直接由 PageCache 的 span 管理。
// - > 256KB：交给系统分配器。
constexpr size_t ALIGNMENT = 8;
constexpr size_t MAX_BYTES = 256 * 1024; // 256KB
constexpr size_t kThreadCacheMaxBytes = 8 * 1024;

// 预留给后续调试/元数据扩展。当前自由链表实现会把 next 指针
// 直接存放在空闲块内部。
struct BlockHeader
{
    size_t size; // 内存块大小
    bool   inUse; // 使用标志
    BlockHeader* next; // 指向下一个内存块
};

// 将用户请求大小映射到紧凑的 size class。
//
// 原始线性映射如果按 8B 步长覆盖到 256KB，需要 32768 个 size class。
// 现在的分段映射让热点小对象路径保持紧凑，同时控制常见大小的内部碎片。
class SizeClass 
{
public:
    // 三段式映射总计 72 个 size class：
    // [1,128] 16 类（8B 步长）+ (128,1024] 28 类（32B 步长）+ (1024,8192] 28 类（256B 步长）
    static constexpr size_t kNumClasses = 72;

    static size_t roundUp(size_t bytes)
    {
        bytes = normalizeSize(bytes);

        if (bytes <= kSmallMaxBytes)
        {
            // 小对象：8B 对齐
            return alignUp(bytes, kSmallAlignment);
        }
        if (bytes <= kMediumMaxBytes)
        {
            // 中对象：在 128B 基址上按 32B 台阶增长
            return alignUp(bytes, kMediumAlignment);
        }
        if (bytes <= kThreadCacheMaxBytes)
        {
            // 较大对象区间：在 1KB 基址上按 256B 台阶增长
            return alignUp(bytes, kLargeAlignment);
        }

        // ThreadCache 范围外对象不参与小对象 size class 对齐
        return bytes;
    }

    static size_t getIndex(size_t bytes)
    {
        bytes = normalizeSize(bytes);

        if (bytes <= kSmallMaxBytes)
        {
            return (alignUp(bytes, kSmallAlignment) / kSmallAlignment) - 1; // [0, 15]
        }
        if (bytes <= kMediumMaxBytes)
        {
            const size_t units = (bytes - kSmallMaxBytes + kMediumAlignment - 1) / kMediumAlignment; // [1, 28]
            // 中对象区间接在小对象之后
            return (kSmallClassCount - 1) + units; // [16, 43]
        }
        if (bytes <= kThreadCacheMaxBytes)
        {
            const size_t units = (bytes - kMediumMaxBytes + kLargeAlignment - 1) / kLargeAlignment; // [1, 28]
            // 大对象区间接在中对象之后
            return (kMediumClassEnd - 1) + units; // [44, 71]
        }

        // 返回哨兵值，表示该请求不属于 ThreadCache size class
        return kNumClasses;
    }

    static size_t classSize(size_t index)
    {
        if (index < kSmallClassCount)
        {
            return (index + 1) * kSmallAlignment;
        }
        if (index < kMediumClassEnd)
        {
            // index=16 对应 160B，index=43 对应 1024B
            return kSmallMaxBytes + (index - kSmallClassCount + 1) * kMediumAlignment;
        }
        if (index < kNumClasses)
        {
            // index=44 对应 1280B，index=71 对应 8192B
            return kMediumMaxBytes + (index - kMediumClassEnd + 1) * kLargeAlignment;
        }

        // 非法 index
        return 0;
    }

    static bool useThreadCache(size_t bytes)
    {
        return bytes <= kThreadCacheMaxBytes;
    }

private:
    static constexpr size_t kSmallMaxBytes = 128;
    static constexpr size_t kMediumMaxBytes = 1024;
    static constexpr size_t kSmallAlignment = 8;
    static constexpr size_t kMediumAlignment = 32;
    static constexpr size_t kLargeAlignment = 256;
    static constexpr size_t kSmallClassCount = kSmallMaxBytes / kSmallAlignment;
    static constexpr size_t kMediumClassCount = (kMediumMaxBytes - kSmallMaxBytes) / kMediumAlignment;
    static constexpr size_t kLargeClassCount = (kThreadCacheMaxBytes - kMediumMaxBytes) / kLargeAlignment;
    static constexpr size_t kMediumClassEnd = kSmallClassCount + kMediumClassCount;

    static_assert(kSmallClassCount + kMediumClassCount + kLargeClassCount == kNumClasses,
                  "size class segment counts must match kNumClasses");

    static constexpr size_t normalizeSize(size_t bytes)
    {
        return bytes < ALIGNMENT ? ALIGNMENT : bytes;
    }

    static constexpr size_t alignUp(size_t bytes, size_t alignment)
    {
        return (bytes + alignment - 1) & ~(alignment - 1);
    }
};

} // 命名空间 Hosea_memoryPool 结束
