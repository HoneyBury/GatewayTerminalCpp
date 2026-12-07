// 用小范围网格验证实体增删、位置更新和范围查询。
#include <gtest/gtest.h>

#include <algorithm>

#include "v2/aoi/spatial_grid.h"

using v2::aoi::EntityId;
using v2::aoi::SpatialGrid;

// ─── 基本运营 ─────────────────────────────────────────────

TEST(V2AoiSpatialGridTest, AddAndSize) {
    SpatialGrid grid(1000, 1000, 100);
    EXPECT_EQ(grid.size(), 0U);

    grid.add(1, 50, 50);
    EXPECT_EQ(grid.size(), 1U);

    grid.add(2, 150, 250);
    EXPECT_EQ(grid.size(), 2U);
}

TEST(V2AoiSpatialGridTest, AddDuplicateIsNoOp) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 100, 200);
    EXPECT_EQ(grid.size(), 1U);
    grid.add(1, 999, 999); // 不同位置，相同的实体 — 被忽视
    EXPECT_EQ(grid.size(), 1U);
}

TEST(V2AoiSpatialGridTest, RemoveExisting) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 10, 20);
    grid.add(2, 30, 40);
    EXPECT_EQ(grid.size(), 2U);

    grid.remove(1);
    EXPECT_EQ(grid.size(), 1U);

    grid.remove(2);
    EXPECT_EQ(grid.size(), 0U);
}

TEST(V2AoiSpatialGridTest, RemoveMissingIsNoOp) {
    SpatialGrid grid(1000, 1000, 100);
    grid.remove(999); // 不存在
    EXPECT_EQ(grid.size(), 0U);
}

TEST(V2AoiSpatialGridTest, ClearEmptiesAll) {
    SpatialGrid grid(1000, 1000, 100);
    for (int i = 1; i <= 50; ++i) {
        grid.add(i, (i * 10) % 1000, (i * 20) % 1000);
    }
    EXPECT_EQ(grid.size(), 50U);
    grid.clear();
    EXPECT_EQ(grid.size(), 0U);
}

// ─── 查询 ────────────────────────────────────────────────────────

TEST(V2AoiSpatialGridTest, QueryReturnsEntitiesInRadius) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 100, 100); // 中央
    grid.add(2, 120, 100); // 距离20 个单位 →可见
    grid.add(3, 100, 120); // 距离20 个单位 →可见
    grid.add(4, 300, 300); // 距离 200 个单位 → 半径=50 不可见

    auto result = grid.query(100, 100, 50);
    // 应含有1,2,3 但不含4
    ASSERT_EQ(result.size(), 3U);
    EXPECT_NE(std::find(result.begin(), result.end(), 1U), result.end());
    EXPECT_NE(std::find(result.begin(), result.end(), 2U), result.end());
    EXPECT_NE(std::find(result.begin(), result.end(), 3U), result.end());
}

TEST(V2AoiSpatialGridTest, QueryNegativeRadiusReturnsEmpty) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 50, 50);
    auto result = grid.query(50, 50, -1);
    EXPECT_TRUE(result.empty());
}

TEST(V2AoiSpatialGridTest, QueryAtWorldBoundary) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 10, 10);   // 接近起源
    grid.add(2, 990, 990); // 在远处的角落

    // 来源查询 — 应该看到实体1
    auto result = grid.query(0, 0, 50);
    ASSERT_EQ(result.size(), 1U);
    EXPECT_EQ(result[0], 1U);

    // 从远角查询 — 应该看到实体 2
    result = grid.query(1000, 1000, 50);
    ASSERT_EQ(result.size(), 1U);
    EXPECT_EQ(result[0], 2U);
}

// ─── 移动 ─────────────────────────────────────────────────────────

TEST(V2AoiSpatialGridTest, MoveUpdatesPosition) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 50, 50);

    // 移动实体远
    grid.move(1, 500, 500);

    // 旧位置应该是空的
    auto result = grid.query(50, 50, 10);
    EXPECT_TRUE(result.empty());

    // 新的位置应该有它
    result = grid.query(500, 500, 10);
    ASSERT_EQ(result.size(), 1U);
    EXPECT_EQ(result[0], 1U);
}

TEST(V2AoiSpatialGridTest, MoveMissingIsNoOp) {
    SpatialGrid grid(1000, 1000, 100);
    grid.move(999, 500, 500); // 不存在
    EXPECT_EQ(grid.size(), 0U);
}

// ─── 细胞保存查询 (返回所有在边界细胞中) ──────

TEST(V2AoiSpatialGridTest, QueryReturnsAllInBoundingCells) {
    SpatialGrid grid(1000, 1000, 100);
    grid.add(1, 100, 100); // 单元 (1,1)
    grid.add(2, 160, 100); // 细胞 (1,1) — dx=60 但相同的细胞
    grid.add(3, 100, 160); // 细胞 (1,1) — dy=60 但相同的细胞
    grid.add(4, 500, 500); // 细胞 (5,5) — 远处，不同的细胞

    auto result = grid.query(100, 100, 50);
    // 网格查询是细胞保守的：从单元 (1,1)
    // 中返回1,2,3,但从远处单元中返回NOT4
    ASSERT_EQ(result.size(), 3U);
    EXPECT_NE(std::find(result.begin(), result.end(), 1U), result.end());
    EXPECT_NE(std::find(result.begin(), result.end(), 2U), result.end());
    EXPECT_NE(std::find(result.begin(), result.end(), 3U), result.end());
}

// ─── 一个单元中的多个实体 ───────────────────────────────

TEST(V2AoiSpatialGridTest, MultipleEntitiesInSameCell) {
    SpatialGrid grid(1000, 1000, 100);
    for (int i = 1; i <= 20; ++i) {
        grid.add(i, 10 + i, 10 + i); // 所有在单元 (0,0) 或 (0,0)/(1,1) 区域
    }
    EXPECT_EQ(grid.size(), 20U);

    // 从中心小半径的查询
    auto result = grid.query(20, 20, 50);
    EXPECT_EQ(result.size(), 20U);
}
