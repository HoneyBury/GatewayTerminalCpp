// 用固定时延记录核对直方图分桶、百分位和空统计值。
#include "v2/benchmark/latency_histogram.h"

#include <gtest/gtest.h>

namespace v2::benchmark {
namespace {

TEST(LatencyHistogramTest, EmptySnapshotIsZero) {
    LatencyHistogram h;
    const auto snap = h.snapshot();
    EXPECT_EQ(snap.total_count, 0);
    EXPECT_EQ(snap.min_ms, 0.0);
    EXPECT_EQ(snap.max_ms, 0.0);
    EXPECT_EQ(snap.p50_ms, 0.0);
    EXPECT_EQ(snap.p90_ms, 0.0);
    EXPECT_EQ(snap.p99_ms, 0.0);
}

TEST(LatencyHistogramTest, SingleRecord) {
    LatencyHistogram h;
    h.record_ms(3.0);
    const auto snap = h.snapshot();
    EXPECT_EQ(snap.total_count, 1);
    EXPECT_DOUBLE_EQ(snap.min_ms, 3.0);
    EXPECT_DOUBLE_EQ(snap.max_ms, 3.0);
}

TEST(LatencyHistogramTest, RecordUsConvertsToMs) {
    LatencyHistogram h;
    h.record_us(2500); // 2.5 ms
    const auto snap = h.snapshot();
    EXPECT_EQ(snap.total_count, 1);
    EXPECT_NEAR(snap.min_ms, 2.5, 0.01);
}

TEST(LatencyHistogramTest, BucketingDistributesCorrectly) {
    LatencyHistogram h;
    // 记录值应在不同的桶中降落
    h.record_ms(0.5);  // 示例：bucket 0: <= 1ms
    h.record_ms(1.5);  // 一个 : <= 2ms
    h.record_ms(4.0);  // 帧 2: <= 5ms
    h.record_ms(8.0);  // 3 个桶：<= 10ms
    h.record_ms(80.0); // 9 个桶：<= 100ms

    const auto snap = h.snapshot();
    EXPECT_EQ(snap.total_count, 5);
    EXPECT_EQ(snap.bucket_counts[0], 1); // 半秒钟
    EXPECT_EQ(snap.bucket_counts[1], 1); // 一个半秒钟
    EXPECT_EQ(snap.bucket_counts[2], 1); // 4.0ms
    EXPECT_EQ(snap.bucket_counts[3], 1); // 8.0ms
    EXPECT_EQ(snap.bucket_counts[9], 1); // 80 分钟
}

TEST(LatencyHistogramTest, PercentileComputation) {
    LatencyHistogram h;
    // 在 3ms (桶 2, <=5ms), 30 在 8ms (桶 3, <=10ms),
    // 15 个80ms (桶9,<=100ms),6 个800ms (桶 17, <=1000ms)
    for (int i = 0; i < 49; ++i)
        h.record_ms(3.0);
    for (int i = 0; i < 30; ++i)
        h.record_ms(8.0);
    for (int i = 0; i < 15; ++i)
        h.record_ms(80.0);
    for (int i = 0; i < 6; ++i)
        h.record_ms(800.0);

    const auto snap = h.snapshot();
    EXPECT_EQ(snap.total_count, 100);
    EXPECT_DOUBLE_EQ(snap.p50_ms, 10.0);   // 第50 位：在桶3 →上限10ms
    EXPECT_DOUBLE_EQ(snap.p90_ms, 100.0);  // 第90 位：在桶 9 -> 上边界 100ms
    EXPECT_DOUBLE_EQ(snap.p99_ms, 1000.0); // 第99 位：在桶17 -> 上限1000ms
}

TEST(LatencyHistogramTest, CapacityGateBucketsHaveFineResolution) {
    LatencyHistogram h;
    h.record_ms(45.0);
    h.record_ms(249.9);
    h.record_ms(390.0);

    const auto snap = h.snapshot();
    EXPECT_EQ(snap.bucket_counts[7], 1);  // 45ms -> <=50ms
    EXPECT_EQ(snap.bucket_counts[12], 1); // 249.9ms -> <=250ms
    EXPECT_EQ(snap.bucket_counts[14], 1); // 390ms -> <=400ms
    EXPECT_DOUBLE_EQ(snap.p99_ms, 400.0);
}

TEST(LatencyHistogramTest, ReleaseGateThresholdHasExactBucket) {
    LatencyHistogram h;
    h.record_ms(249.9);

    EXPECT_DOUBLE_EQ(h.snapshot().p99_ms, 250.0);
}

TEST(LatencyHistogramTest, DrainResetsCounters) {
    LatencyHistogram h;
    h.record_ms(5.0);
    h.record_ms(10.0);

    const auto snap1 = h.drain();
    EXPECT_EQ(snap1.total_count, 2);

    const auto snap2 = h.snapshot();
    EXPECT_EQ(snap2.total_count, 0);
    EXPECT_EQ(h.total_count(), 0);
}

TEST(LatencyHistogramTest, NegativeLatencyIgnored) {
    LatencyHistogram h;
    h.record_ms(-1.0);
    EXPECT_EQ(h.total_count(), 0);
}

} // namespace
} // namespace v2::benchmark
