// 通过访问顺序和有限容量验证 LRU 淘汰与查询行为。
#include <gtest/gtest.h>

#include "v2/data/lru_cache.h"

// ─── 基本设置和获取 ────────────────────────────────────────────

TEST(V2LruCacheTest, LruCacheBasicPutAndGet) {
    v2::data::LruCache<int, int> cache;

    cache.put(1, 100);
    cache.put(2, 200);
    cache.put(3, 300);

    auto v1 = cache.get(1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(*v1, 100);

    auto v2 = cache.get(2);
    ASSERT_NE(v2, nullptr);
    EXPECT_EQ(*v2, 200);

    auto v3 = cache.get(3);
    ASSERT_NE(v3, nullptr);
    EXPECT_EQ(*v3, 300);
}

// ─── 获取失踪回报 ──────────────────────────────────

TEST(V2LruCacheTest, LruCacheGetMissingReturnsNullptr) {
    v2::data::LruCache<int, int> cache;
    cache.put(1, 100);

    auto result = cache.get(999);
    EXPECT_EQ(result, nullptr);
}

// ─── 在能力的时候，最老的人会被赶走 ───────────────────────────────

TEST(V2LruCacheTest, LruCacheEvictsOldestWhenAtCapacity) {
    v2::data::LruCache<int, int> cache(3);

    cache.put(1, 100);
    cache.put(2, 200);
    cache.put(3, 300);

    // 如果插入第四个项目，就会驱逐钥匙1.
    cache.put(4, 400);

    EXPECT_EQ(cache.size(), 3U);
    EXPECT_EQ(cache.get(1), nullptr); // 被驱逐出境
    ASSERT_NE(cache.get(4), nullptr);
    EXPECT_EQ(*cache.get(4), 400);

    // 剩下的项目可访问
    ASSERT_NE(cache.get(2), nullptr);
    EXPECT_EQ(*cache.get(2), 200);
    ASSERT_NE(cache.get(3), nullptr);
    EXPECT_EQ(*cache.get(3), 300);
}

// ─── 获取更新LRU命令 ────────────────────────────────────────

TEST(V2LruCacheTest, LruCacheGetUpdatesLruOrder) {
    v2::data::LruCache<int, int> cache(3);

    cache.put(1, 100);
    cache.put(2, 200);
    cache.put(3, 300);

    // 访问中间项 (关键 1),使其最近使用。
    // 现在应该是1,3,2.
    // 所以关键2 现在是LRU应该先被驱逐出境。
    (void)cache.get(1);

    cache.put(4, 400); // 应该驱逐钥匙2 (LRU)

    EXPECT_EQ(cache.get(2), nullptr); // 被驱逐出境
    ASSERT_NE(cache.get(1), nullptr);
    EXPECT_EQ(*cache.get(1), 100);
    ASSERT_NE(cache.get(3), nullptr);
    EXPECT_EQ(*cache.get(3), 300);
    ASSERT_NE(cache.get(4), nullptr);
    EXPECT_EQ(*cache.get(4), 400);
}

// ─── 输入重复更新值 ──────────────────────────────────

TEST(V2LruCacheTest, LruCachePutDuplicateUpdatesValue) {
    v2::data::LruCache<int, int> cache(3);

    cache.put(1, 100);
    cache.put(1, 999); // 更新值

    auto v = cache.get(1);
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(*v, 999);
    EXPECT_EQ(cache.size(), 1U);
}

// ─── 删除删除项 ──────────────────────────────────────────

TEST(V2LruCacheTest, LruCacheRemoveDeletesItem) {
    v2::data::LruCache<int, int> cache;

    cache.put(1, 100);
    cache.put(2, 200);
    EXPECT_EQ(cache.size(), 2U);

    cache.remove(1);
    EXPECT_EQ(cache.size(), 1U);
    EXPECT_EQ(cache.get(1), nullptr);
    ASSERT_NE(cache.get(2), nullptr);
    EXPECT_EQ(*cache.get(2), 200);
}

// ─── 清除所有空白 ────────────────────────────────────────────

TEST(V2LruCacheTest, LruCacheClearEmptiesAll) {
    v2::data::LruCache<int, int> cache;

    cache.put(1, 100);
    cache.put(2, 200);
    cache.put(3, 300);
    EXPECT_EQ(cache.size(), 3U);

    cache.clear();
    EXPECT_EQ(cache.size(), 0U);
    EXPECT_EQ(cache.get(1), nullptr);
    EXPECT_EQ(cache.get(2), nullptr);
    EXPECT_EQ(cache.get(3), nullptr);
}

// ─── 尺寸和MaxSize ─────────────────────────────────────────────

TEST(V2LruCacheTest, LruCacheSizeAndMaxSize) {
    v2::data::LruCache<int, int> cache(5);

    EXPECT_EQ(cache.size(), 0U);
    EXPECT_EQ(cache.max_size(), 5U);

    cache.put(1, 100);
    EXPECT_EQ(cache.size(), 1U);
    cache.put(2, 200);
    EXPECT_EQ(cache.size(), 2U);

    // 默认 max_size
    v2::data::LruCache<int, int> default_cache;
    EXPECT_EQ(default_cache.max_size(), 10000U);
}

// ─── 包含正确的回复 ───────────────────────────────────

TEST(V2LruCacheTest, LruCacheContainsReturnsCorrectly) {
    v2::data::LruCache<int, int> cache;

    cache.put(1, 100);
    cache.put(2, 200);

    EXPECT_TRUE(cache.contains(1));
    EXPECT_TRUE(cache.contains(2));
    EXPECT_FALSE(cache.contains(3));

    cache.remove(1);
    EXPECT_FALSE(cache.contains(1));
}
