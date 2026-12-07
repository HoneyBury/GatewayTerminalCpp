// 从 SDK 业务入口覆盖断线、连接失败和多客户端独立状态。
// 3.0.0 版本 V4 : 错误路径和边界测试 SDK -服务器集成

#include "boost_gateway/sdk/sdk_client.h"
#include <gtest/gtest.h>
#include <thread>

namespace sdk = boost_gateway::sdk;
using namespace std::chrono_literals;

// ─── 连接错误 ──────────────────────────────────────────────────

TEST(ErrorPathsTest, ConnectToClosedPortReturnsError) {
    sdk::SdkClient client;
    // 端口0 已保留，应立即失效。
    bool ok = client.connect("127.0.0.1", 0, 500ms);
    EXPECT_FALSE(ok);
}

TEST(ErrorPathsTest, LoginWithoutConnectionReturnsError) {
    sdk::SdkClient client;
    auto result = client.login("test", "token", 100ms);
    EXPECT_FALSE(result.ok);
}

TEST(ErrorPathsTest, RoomOpsWithoutConnectionReturnError) {
    sdk::SdkClient client;
    EXPECT_FALSE(client.create_room("r", 100ms).ok);
    EXPECT_FALSE(client.join_room("r", 100ms).ok);
    EXPECT_FALSE(client.leave_room("r", 100ms).ok);
    EXPECT_FALSE(client.set_ready(true, 100ms).ok);
}

// ─── 同期客户 ─────────────────────────────────────────────────

TEST(ErrorPathsTest, MultipleClientsIndependentLifecycle) {
    sdk::SdkClient c1, c2, c3;
    // 所有的连接都不能独立 (没有服务器)
    c1.connect("127.0.0.1", 1, 100ms);
    c2.connect("127.0.0.1", 1, 100ms);
    c3.connect("127.0.0.1", 1, 100ms);

    // 断开连接不能崩溃
    c1.disconnect();
    c2.disconnect();
    c3.disconnect();
    SUCCEED();
}

// ─── SDK 结果默认 ────────────────────────────────────────────────

TEST(ErrorPathsTest, ResultTypesDefaultToFailure) {
    sdk::LoginResult lr;
    EXPECT_FALSE(lr.ok);
    EXPECT_EQ(lr.error_code, 0);

    sdk::RoomResult rr;
    EXPECT_FALSE(rr.ok);

    sdk::BattleStartResult br;
    EXPECT_FALSE(br.ok);

    sdk::BattleInputResult bi;
    EXPECT_FALSE(bi.ok);

    sdk::EchoResult er;
    EXPECT_FALSE(er.ok);
}

// ─── 召回安全 ────────────────────────────────────────────────────

TEST(ErrorPathsTest, PushCallbackNotInvokedWithoutConnection) {
    sdk::SdkClient client;
    int invoked = 0;
    client.on_push([&](const sdk::PushMessage&) { ++invoked; });

    // 没有连接 — 不应调用回调
    EXPECT_EQ(invoked, 0);

    client.disconnect(); // 应不会崩溃
    EXPECT_EQ(invoked, 0);
}
