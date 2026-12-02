// 从 SDK 业务入口覆盖断线、连接失败和多客户端独立状态。
// v3.0.0 V4: Error path and boundary tests for SDK-server integration

#include "boost_gateway/sdk/sdk_client.h"
#include <gtest/gtest.h>
#include <thread>

namespace sdk = boost_gateway::sdk;
using namespace std::chrono_literals;

// ─── Connection errors ──────────────────────────────────────────────────

TEST(ErrorPathsTest, ConnectToClosedPortReturnsError) {
    sdk::SdkClient client;
    // Port 0 is reserved, should fail immediately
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

// ─── Concurrent clients ─────────────────────────────────────────────────

TEST(ErrorPathsTest, MultipleClientsIndependentLifecycle) {
    sdk::SdkClient c1, c2, c3;
    // All should fail to connect independently (no server)
    c1.connect("127.0.0.1", 1, 100ms);
    c2.connect("127.0.0.1", 1, 100ms);
    c3.connect("127.0.0.1", 1, 100ms);

    // Disconnect should not crash
    c1.disconnect();
    c2.disconnect();
    c3.disconnect();
    SUCCEED();
}

// ─── SDK result defaults ────────────────────────────────────────────────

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

// ─── Callback safety ────────────────────────────────────────────────────

TEST(ErrorPathsTest, PushCallbackNotInvokedWithoutConnection) {
    sdk::SdkClient client;
    int invoked = 0;
    client.on_push([&](const sdk::PushMessage&) { ++invoked; });

    // No connection — callback should not be invoked
    EXPECT_EQ(invoked, 0);

    client.disconnect(); // should not crash
    EXPECT_EQ(invoked, 0);
}
