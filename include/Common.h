#pragma once
#include <cstddef>
#include <atomic>
#include <array>
#include <algorithm>

namespace Hosea_memoryPool 
{
// Global allocation policy:
// - <= 8KB: managed by ThreadCache/CentralCache size classes.
// - (8KB, 256KB]: managed directly by PageCache spans.
// - > 256KB: delegated to the system allocator.
constexpr size_t ALIGNMENT = 8;
constexpr size_t MAX_BYTES = 256 * 1024; // 256KB
constexpr size_t kThreadCacheMaxBytes = 8 * 1024;

// Reserved for future debug/metadata extensions. The current free-list
// implementation stores the next pointer directly in idle blocks.
struct BlockHeader
{
    size_t size; // 内存块大小
    bool   inUse; // 使用标志
    BlockHeader* next; // 指向下一个内存块
};

// Maps user request sizes to compact size classes.
//
// The original linear mapping would need 32768 classes for 8-byte steps up to
// 256KB. This segmented mapping keeps the hot small-object path compact while
// still bounding internal fragmentation for common sizes.
class SizeClass 
{
public:
    // 3段式映射总计72个class：
    // [1,128] 16类(8B步长) + (128,1024] 28类(32B步长) + (1024,8192] 28类(256B步长)
    static constexpr size_t kNumClasses = 72;

    static size_t roundUp(size_t bytes)
    {
        if (bytes == 0)
        {
            bytes = ALIGNMENT;
        }

        if (bytes <= 128)
        {
            // 小对象：8B 对齐
            return (bytes + 8 - 1) & ~(8 - 1);
        }
        if (bytes <= 1024)
        {
            // 中对象：在 128B 基址上按 32B 台阶增长
            return 128 + ((bytes - 128 + 32 - 1) / 32) * 32;
        }
        if (bytes <= kThreadCacheMaxBytes)
        {
            // 大小对象边界内：在 1KB 基址上按 256B 台阶增长
            return 1024 + ((bytes - 1024 + 256 - 1) / 256) * 256;
        }

        // ThreadCache范围外对象不参与小对象size class对齐
        return bytes;
    }

    static size_t getIndex(size_t bytes)
    {
        if (bytes == 0)
        {
            bytes = ALIGNMENT;
        }

        if (bytes <= 128)
        {
            const size_t rounded = (bytes + 8 - 1) & ~(8 - 1);
            return rounded / 8 - 1; // [0, 15]
        }
        if (bytes <= 1024)
        {
            const size_t units = (bytes - 128 + 32 - 1) / 32; // [1, 28]
            // 中对象区间接在小对象之后
            return 15 + units; // [16, 43]
        }
        if (bytes <= kThreadCacheMaxBytes)
        {
            const size_t units = (bytes - 1024 + 256 - 1) / 256; // [1, 28]
            // 大对象区间接在中对象之后
            return 43 + units; // [44, 71]
        }

        // 返回哨兵值，表示该请求不属于ThreadCache size class
        return kNumClasses;
    }

    static size_t classSize(size_t index)
    {
        if (index < 16)
        {
            return (index + 1) * 8;
        }
        if (index < 44)
        {
            // index=16 对应 160B，index=43 对应 1024B
            return 128 + (index - 15) * 32;
        }
        if (index < kNumClasses)
        {
            // index=44 对应 1280B，index=71 对应 8192B
            return 1024 + (index - 43) * 256;
        }

        // 非法index
        return 0;
    }

    static bool useThreadCache(size_t bytes)
    {
        if (bytes == 0)
        {
            bytes = ALIGNMENT;
        }
        return bytes <= kThreadCacheMaxBytes;
    }
};

} // namespace Hosea_memoryPool
