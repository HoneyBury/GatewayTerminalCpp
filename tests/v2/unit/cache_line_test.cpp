// 通过大小和对齐断言核对热点字段隔离使用的类型布局。
#include <gtest/gtest.h>

#include <cstddef>
#include <string>

#include "v2/memory/cache_line.h"

using v2::memory::CacheLinePad;
using v2::memory::HotCold;
using v2::memory::kCacheLineSize;

TEST(V2CacheLineTest, CacheLineSizeIs64) {
    EXPECT_EQ(kCacheLineSize, 64U);
}

TEST(V2CacheLineTest, CacheLinePadHasCorrectSize) {
    EXPECT_EQ(sizeof(CacheLinePad), kCacheLineSize);
}

TEST(V2CacheLineTest, CacheLinePadHasCorrectAlignment) {
    EXPECT_EQ(alignof(CacheLinePad), kCacheLineSize);
}

TEST(V2CacheLineTest, HotColdDefaultConstruction) {
    HotCold<int, double> hc;
    EXPECT_EQ(hc.hot(), 0);
    EXPECT_EQ(hc.hot(), 0.0); // 默认的双倍
}

// 事实上，单独测试：
TEST(V2CacheLineTest, HotColdHotAccessor) {
    HotCold<int, double> hc;
    hc.hot() = 42;
    EXPECT_EQ(hc.hot(), 42);
}

TEST(V2CacheLineTest, HotColdColdAccessor) {
    HotCold<int, double> hc;
    hc.cold() = 3.14;
    EXPECT_DOUBLE_EQ(hc.cold(), 3.14);
}

TEST(V2CacheLineTest, HotColdSizeExceedsTwoCacheLines) {
    // 示例：HotStorage(64) + CacheLinePad(64) + ColdStorage(64) = 192 >= 128
    EXPECT_GE(sizeof(HotCold<int, int>), kCacheLineSize * 2);
}

TEST(V2CacheLineTest, HotColdWithComplexTypes) {
    HotCold<std::string, std::string> hc;
    hc.hot() = "hello";
    hc.cold() = "world";
    EXPECT_EQ(hc.hot(), "hello");
    EXPECT_EQ(hc.cold(), "world");
}

TEST(V2CacheLineTest, AlignAsMacroUsage) {
    // 检查我们可以使用直线。 kCacheLineSize) 一个结构
    struct alignas(kCacheLineSize) AlignedStruct {
        int x = 0;
    };
    EXPECT_EQ(alignof(AlignedStruct), kCacheLineSize);
    EXPECT_GE(sizeof(AlignedStruct), kCacheLineSize);
}
