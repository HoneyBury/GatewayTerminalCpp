// 通过令牌消耗和补充验证限流边界，容量不会随时间超出配置。
#include <gtest/gtest.h>

#include <thread>

#include "net/client_protocol_ids.h"
#include "v2/gateway/rate_limiter.h"

namespace v2::gateway {
namespace {

// ============================================================================
// TokenBucket单位测试
// ============================================================================

TEST(TokenBucketTest, InitialStateHasFullCapacity) {
    const TokenBucket bucket(100, 10);
    EXPECT_DOUBLE_EQ(bucket.current, 100.0);
    EXPECT_DOUBLE_EQ(bucket.capacity, 100.0);
    EXPECT_DOUBLE_EQ(bucket.refill_rate, 10.0);
}

TEST(TokenBucketTest, TryConsumeDrainsTokens) {
    TokenBucket bucket(10, 10);

    EXPECT_TRUE(bucket.try_consume(3));
    EXPECT_DOUBLE_EQ(bucket.current, 7.0);

    EXPECT_TRUE(bucket.try_consume(7));
    EXPECT_NEAR(bucket.current, 0.0, 0.01);

    // 如果失败 — 没有代币剩下
    EXPECT_FALSE(bucket.try_consume(1));
}

TEST(TokenBucketTest, RefillsOverTime) {
    TokenBucket bucket(100, 100);

    // 完全排空
    EXPECT_TRUE(bucket.try_consume(100));
    EXPECT_DOUBLE_EQ(bucket.current, 0.0);

    // 等待~500ms →应该积累 ~50 个代币
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    bucket.refill();

    // 允许慷慨宽容(15),避免繁忙的跑者出现故障CI
    EXPECT_NEAR(bucket.current, 50.0, 15.0);
}

TEST(TokenBucketTest, NeverExceedsCapacity) {
    TokenBucket bucket(50, 50);

    // 等待需要的时间过去了。
    std::this_thread::sleep_for(std::chrono::seconds(2));
    bucket.refill();

    // 不应超过容量
    EXPECT_DOUBLE_EQ(bucket.current, 50.0);
}

// ============================================================================
// RateLimiter集成测试
// ============================================================================

TEST(RateLimiterTest, AllowsFirstRequest) {
    RateLimiter::Config config;
    config.connection_limit = 10;
    config.ip_limit = 100;
    config.user_limit = 100;
    config.login_limit = 100;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.session_id = 1;
    env.protocol_message_id = 1001; // 不登录

    const auto result = limiter.check(env, 1, "1.2.3.4");
    EXPECT_TRUE(result.allowed);
    EXPECT_TRUE(result.reason.empty());
    EXPECT_EQ(result.retry_after_ms, 0);
}

TEST(RateLimiterTest, BlocksAfterExhaustingConnectionLimit) {
    RateLimiter::Config config;
    config.connection_limit = 3;
    config.ip_limit = 1000;
    config.user_limit = 1000;
    config.login_limit = 1000;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.session_id = 42;
    env.protocol_message_id = 1001;

    // 首先应该允许3 项申请
    EXPECT_TRUE(limiter.check(env, 42, "ip1").allowed);
    EXPECT_TRUE(limiter.check(env, 42, "ip1").allowed);
    EXPECT_TRUE(limiter.check(env, 42, "ip1").allowed);

    // 第四请求应被阻止
    const auto result = limiter.check(env, 42, "ip1");
    EXPECT_FALSE(result.allowed);
    EXPECT_EQ(result.reason, "connection_rate_limited");
    EXPECT_GT(result.retry_after_ms, 0);
}

TEST(RateLimiterTest, BlocksAfterExhaustingUserLimit) {
    RateLimiter::Config config;
    config.connection_limit = 1000;
    config.ip_limit = 1000;
    config.user_limit = 3;
    config.login_limit = 1000;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.session_id = 1;
    env.protocol_message_id = 1001;

    // 应允许第3 项 "alice"申请
    EXPECT_TRUE(limiter.check(env, 1, "ip_a", "alice").allowed);
    EXPECT_TRUE(limiter.check(env, 1, "ip_a", "alice").allowed);
    EXPECT_TRUE(limiter.check(env, 1, "ip_a", "alice").allowed);

    // 第4 项 "alice"请求应被阻止
    const auto result = limiter.check(env, 1, "ip_a", "alice");
    EXPECT_FALSE(result.allowed);
    EXPECT_EQ(result.reason, "user_rate_limited");
    EXPECT_GT(result.retry_after_ms, 0);
}

TEST(RateLimiterTest, BlocksAfterExhaustingIpLimit) {
    RateLimiter::Config config;
    config.connection_limit = 1000;
    config.message_type_limit = 1000;
    config.ip_limit = 3;
    config.user_limit = 1000;
    config.login_limit = 1000;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.protocol_message_id = 1001;

    env.session_id = 1;
    EXPECT_TRUE(limiter.check(env, 1, "10.0.0.7").allowed);
    env.session_id = 2;
    EXPECT_TRUE(limiter.check(env, 2, "10.0.0.7").allowed);
    env.session_id = 3;
    EXPECT_TRUE(limiter.check(env, 3, "10.0.0.7").allowed);
    env.session_id = 4;

    const auto result = limiter.check(env, 4, "10.0.0.7");
    EXPECT_FALSE(result.allowed);
    EXPECT_EQ(result.reason, "ip_rate_limited");
    EXPECT_GT(result.retry_after_ms, 0);
}

TEST(RateLimiterTest, BlocksAfterExhaustingMessageTypeLimit) {
    RateLimiter::Config config;
    config.connection_limit = 1000;
    config.message_type_limit = 3;
    config.ip_limit = 1000;
    config.user_limit = 1000;
    config.login_limit = 1000;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.protocol_message_id = 3001;

    env.session_id = 1;
    EXPECT_TRUE(limiter.check(env, 1, "ip1").allowed);
    env.session_id = 2;
    EXPECT_TRUE(limiter.check(env, 2, "ip2").allowed);
    env.session_id = 3;
    EXPECT_TRUE(limiter.check(env, 3, "ip3").allowed);
    env.session_id = 4;

    const auto result = limiter.check(env, 4, "ip4");
    EXPECT_FALSE(result.allowed);
    EXPECT_EQ(result.reason, "message_type_rate_limited");
    EXPECT_GT(result.retry_after_ms, 0);
}

TEST(RateLimiterTest, ClosingConnectionRetainsUserBudgetUntilIdle) {
    RateLimiter::Config config;
    config.user_limit = 1;
    RateLimiter limiter(config);
    const ClientEnvelope request{.protocol_message_id = net::protocol::kRoomCreateRequest,
                                 .body = {}};

    ASSERT_TRUE(limiter.check(request, 1, {}, "reconnect_user").allowed);
    limiter.close_session(1);
    EXPECT_EQ(limiter.counts().connections, 0U);
    EXPECT_EQ(limiter.counts().users, 1U);

    const auto retried = limiter.check(request, 2, {}, "reconnect_user");
    EXPECT_FALSE(retried.allowed);
    EXPECT_EQ(retried.reason, "user_rate_limited");
    limiter.close_session(2);
    limiter.prune_idle(RateLimiter::Clock::now() + RateLimiter::kIdleRetention);
    EXPECT_EQ(limiter.counts().users, 0U);
    EXPECT_TRUE(limiter.check(request, 3, {}, "reconnect_user").allowed);
}

TEST(RateLimiterTest, AllowsDifferentUsersIndependently) {
    RateLimiter::Config config;
    config.connection_limit = 1000;
    config.ip_limit = 1000;
    config.user_limit = 3;
    config.login_limit = 1000;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.protocol_message_id = 1001;

    // 排气极限
    env.session_id = 10;
    EXPECT_TRUE(limiter.check(env, 10, "ip_a", "alice").allowed);
    EXPECT_TRUE(limiter.check(env, 10, "ip_a", "alice").allowed);
    EXPECT_TRUE(limiter.check(env, 10, "ip_a", "alice").allowed);
    EXPECT_FALSE(limiter.check(env, 10, "ip_a", "alice").allowed);

    // Bob(不同会话，不同的IP)仍应允许。
    env.session_id = 20;
    EXPECT_TRUE(limiter.check(env, 20, "ip_b", "bob").allowed);
    EXPECT_TRUE(limiter.check(env, 20, "ip_b", "bob").allowed);
    EXPECT_TRUE(limiter.check(env, 20, "ip_b", "bob").allowed);
    EXPECT_FALSE(limiter.check(env, 20, "ip_b", "bob").allowed);
}

TEST(RateLimiterTest, RateLimitsLoginAggressively) {
    RateLimiter::Config config;
    config.connection_limit = 1000;
    config.ip_limit = 1000;
    config.user_limit = 1000;
    config.login_limit = 3;
    RateLimiter limiter(config);

    ClientEnvelope env;
    env.session_id = 1;
    env.protocol_message_id = 2001; // kLoginRequest

    // 第3 次登录应被允许
    EXPECT_TRUE(limiter.check(env, 1, "ip1").allowed);
    EXPECT_TRUE(limiter.check(env, 1, "ip1").allowed);
    EXPECT_TRUE(limiter.check(env, 1, "ip1").allowed);

    // 第四次登录应被攻击性登录限制阻止
    const auto login_result = limiter.check(env, 1, "ip1");
    EXPECT_FALSE(login_result.allowed);
    EXPECT_EQ(login_result.reason, "login_rate_limited");
    EXPECT_GT(login_result.retry_after_ms, 0);

    // 同一个会议的非登录消息仍然应该被允许
    env.protocol_message_id = 3001;
    EXPECT_TRUE(limiter.check(env, 1, "ip1").allowed);
}

} // namespace
} // namespace v2::gateway
