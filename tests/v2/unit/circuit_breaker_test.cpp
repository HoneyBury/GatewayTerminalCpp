// 覆盖关闭、熔断、半开状态和请求探测的转换条件。
#include <gtest/gtest.h>

#include <thread>

#include "v2/service/circuit_breaker.h"

using v2::service::CircuitBreaker;
using v2::service::CircuitBreakerOptions;
using v2::service::CircuitBreakerState;

// ─── 起始状态是 CLOSED ────────────────────────────────────────

TEST(V2CircuitBreakerTest, InitialStateIsClosed) {
    CircuitBreaker cb;
    EXPECT_EQ(cb.state(), CircuitBreakerState::kClosed);
    EXPECT_EQ(cb.failure_count(), 0);
    EXPECT_TRUE(cb.allow_request());
}

// ─── CLOSED → OPEN连续故障后 ───────────────────────

TEST(V2CircuitBreakerTest, OpensAfterConsecutiveFailures) {
    CircuitBreakerOptions opts{.failure_threshold = 3};
    CircuitBreaker cb(opts);

    EXPECT_TRUE(cb.allow_request());
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kClosed);

    EXPECT_TRUE(cb.allow_request());
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kClosed);

    EXPECT_TRUE(cb.allow_request());
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kOpen);
}

// ─── OPEN拒绝申请 ──────────────────────────────────────────

TEST(V2CircuitBreakerTest, OpenRejectsRequests) {
    CircuitBreakerOptions opts{.failure_threshold = 1, .timeout = std::chrono::milliseconds(1000)};
    CircuitBreaker cb(opts);

    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kOpen);
    EXPECT_FALSE(cb.allow_request());
    EXPECT_FALSE(cb.allow_request());
}

// ─── OPEN 过渡到 HALF_OPEN 在截止日期后 ────────────────────

TEST(V2CircuitBreakerTest, TransitionsToHalfOpenAfterTimeout) {
    CircuitBreakerOptions opts{.failure_threshold = 1, .timeout = std::chrono::milliseconds(50)};
    CircuitBreaker cb(opts);

    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kOpen);

    // 等待时间休息
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    EXPECT_TRUE(cb.allow_request());
    EXPECT_EQ(cb.state(), CircuitBreakerState::kHalfOpen);
}

// ─── HALF_OPEN成功返回CLOSED ────────────────────────────

TEST(V2CircuitBreakerTest, HalfOpenSuccessReturnsToClosed) {
    CircuitBreakerOptions opts{.failure_threshold = 2,
                               .timeout = std::chrono::milliseconds(50),
                               .half_open_max_requests = 2};
    CircuitBreaker cb(opts);

    // 旅行打断器
    cb.on_failure();
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kOpen);

    // 等待，探测
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_TRUE(cb.allow_request());
    EXPECT_EQ(cb.state(), CircuitBreakerState::kHalfOpen);

    cb.on_success();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kHalfOpen);
    cb.on_success();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kClosed);
    EXPECT_EQ(cb.failure_count(), 0);
}

// ─── HALF_OPEN失败回归OPEN ────────────────────────────

TEST(V2CircuitBreakerTest, HalfOpenFailureGoesBackToOpen) {
    CircuitBreakerOptions opts{.failure_threshold = 2, .timeout = std::chrono::milliseconds(50)};
    CircuitBreaker cb(opts);

    // 旅行到 OPEN
    cb.on_failure();
    cb.on_failure();

    // 待，然后去 HALF_OPEN
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_TRUE(cb.allow_request());
    EXPECT_EQ(cb.state(), CircuitBreakerState::kHalfOpen);

    // 在 HALF_OPEN →返回OPEN中失败
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kOpen);
    EXPECT_FALSE(cb.allow_request());
}

// ─── CLOSED重设故障计数的成功 ─────────────────────────

TEST(V2CircuitBreakerTest, SuccessResetsFailureCount) {
    CircuitBreakerOptions opts{.failure_threshold = 3};
    CircuitBreaker cb(opts);

    cb.on_failure();
    cb.on_failure();
    EXPECT_EQ(cb.failure_count(), 2);

    cb.on_success();
    EXPECT_EQ(cb.failure_count(), 0);

    // 另外两次失败不应该发生 (计量器重新设置)
    cb.on_failure();
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kClosed);
}

// ─── 重新设置() 返回 CLOSED ──────────────────────────────────────

TEST(V2CircuitBreakerTest, ResetReturnsToClosed) {
    CircuitBreaker cb;
    cb.on_failure();
    cb.on_failure();
    cb.on_failure();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kOpen);

    cb.reset();
    EXPECT_EQ(cb.state(), CircuitBreakerState::kClosed);
    EXPECT_EQ(cb.failure_count(), 0);
    EXPECT_TRUE(cb.allow_request());
}
