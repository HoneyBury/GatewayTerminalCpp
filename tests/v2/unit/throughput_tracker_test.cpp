// 核对吞吐快照的计数、速率计算以及重置后的初始状态。
#include "v2/benchmark/throughput_tracker.h"

#include <gtest/gtest.h>

#include <thread>

namespace v2::benchmark {
namespace {

TEST(ThroughputTrackerTest, InitialStateIsZero) {
    ThroughputTracker t(2, 4);
    const auto snap = t.snapshot();
    EXPECT_EQ(snap.total_count, 0);
    EXPECT_EQ(snap.rate_per_second, 0.0);
    EXPECT_EQ(snap.window_seconds, 2);
}

TEST(ThroughputTrackerTest, RecordIncrementsCount) {
    ThroughputTracker t(2, 4);
    t.record();
    t.record(5);

    EXPECT_EQ(t.total_count(), 6);
    const auto snap = t.snapshot();
    EXPECT_EQ(snap.total_count, 6);
}

TEST(ThroughputTrackerTest, RateComputation) {
    ThroughputTracker t(2, 4); // 两个秒钟的窗口

    // 记录100 个消息 — 应该显示50/s 的速度
    for (int i = 0; i < 100; ++i) {
        t.record();
    }

    const auto snap = t.snapshot();
    EXPECT_EQ(snap.total_count, 100);
    EXPECT_GT(snap.rate_per_second, 0.0);
}

TEST(ThroughputTrackerTest, ResetClearsAll) {
    ThroughputTracker t(2, 4);
    t.record(10);
    t.reset();

    EXPECT_EQ(t.total_count(), 0);
    const auto snap = t.snapshot();
    EXPECT_EQ(snap.total_count, 0);
    EXPECT_EQ(snap.rate_per_second, 0.0);
}

TEST(ThroughputTrackerTest, WindowSlidingReducesRate) {
    ThroughputTracker t(1, 10); // 一秒钟的窗口，10 个桶 = 每一个100ms

    // 记录并等到窗户滑动
    t.record(50);
    const auto snap1 = t.snapshot();
    EXPECT_GT(snap1.rate_per_second, 0.0);

    // 等到桶的期限过去了。
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));

    const auto snap2 = t.snapshot();
    EXPECT_LT(snap2.rate_per_second, snap1.rate_per_second);
}

TEST(ThroughputTrackerTest, LargeBurstDoesNotCrash) {
    ThroughputTracker t(5, 10);
    for (int i = 0; i < 10000; ++i) {
        t.record(100);
    }
    const auto snap = t.snapshot();
    EXPECT_EQ(snap.total_count, 10000 * 100);
    EXPECT_GT(snap.rate_per_second, 0.0);
}

} // namespace
} // namespace v2::benchmark
