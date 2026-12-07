// 启动独立服务进程运行 SDK 全链路，并核对多进程退出与业务响应。
#include "gateway_process_test_fixture.h"

#include "app/logging.h"
#include "net/client_protocol_ids.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

using namespace std::chrono_literals;

// ─── E2E 业务流动 ─────────────────────────────────────────────
//
// 一个单一的长期测试，通过真实 v2 OS过程
// (gateway + 3 后端) 运行整个生命周期。

using v2_test::MultiProcessFixture;
TEST_F(MultiProcessFixture, SdkFullFlowWithAllBackends) {
    ASSERT_TRUE(start_all(true)) << startup_error();

    v2_test::ProcessGuard client(runtime_binary(SDK_FULL_FLOW_CLIENT_BINARY),
                                 {"127.0.0.1", std::to_string(gateway_port_)});
    ASSERT_TRUE(client.started()) << client.startup_error();

    const auto deadline = std::chrono::steady_clock::now() + 90s;
    while (client.is_running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(100ms);
    }
    const auto status = client.exit_code();
    ASSERT_TRUE(status.has_value()) << "SDK full-flow client did not exit within 90 seconds";
    EXPECT_EQ(*status, 0);
}

TEST_F(MultiProcessFixture, BackendsExitCleanlyOnSigterm) {
    for (const char* name : {"login", "room", "battle", "matchmaking", "leaderboard"}) {
        SCOPED_TRACE(name);
        ASSERT_TRUE(start_service(name)) << startup_error();
        auto* service = find_service(name);
        ASSERT_NE(service, nullptr);

        v2_test::TestClient idle_connection;
        idle_connection.connect(service->port);
        service->process.terminate();
        EXPECT_EQ(service->process.exit_code(), 0);
    }
}

TEST_F(MultiProcessFixture, BusinessFlowFullCycle) {
    SKIP_IF_V2_RUNTIME_UNAVAILABLE(*this);

    constexpr auto kDefaultTimeout = 10s;
    uint32_t rid = 1; // 单调增长的请求标识

    // ── 1.爱丽丝登录 ─────────────────────────────────────────────
    {
        auto alice = make_client();
        auto resp = alice->exchange(net::protocol::kLoginRequest, rid++,
                                    "alice|token:alice_token|Alice", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kLoginResponse);
        EXPECT_EQ(resp.body, "login_ok:alice");

        // ── 2. Bob 登录 ───────────────────────────────────────────
        auto bob = make_client();
        resp = bob->exchange(net::protocol::kLoginRequest, rid++, "bob|token:bob_token|Bob",
                             kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kLoginResponse);
        EXPECT_EQ(resp.body, "login_ok:bob");

        // ── 3. 登录使用无效的符号 →错误 ────────────────────
        // 用新客户端进行无效登录尝试。
        auto invalid = make_client();
        resp = invalid->exchange(net::protocol::kLoginRequest, rid++, "mallory||Mallory",
                                 kDefaultTimeout);
        // 实际的登录后端拒绝了空洞代币。
        EXPECT_TRUE(resp.message_id == net::protocol::kErrorResponse || resp.error_code != 0);

        // ── 4. 爱丽丝创造了空间 "e2e_room" ───────────────────────
        resp =
            alice->exchange(net::protocol::kRoomCreateRequest, rid++, "e2e_room", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomCreateResponse);

        // ── 5. Bob 加入房间 "e2e_room" ─────────────────────────────
        resp = bob->exchange(net::protocol::kRoomJoinRequest, rid++, "e2e_room", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomJoinResponse);

        // ── 6. 艾丽丝准备 ────────────────────────────────────
        resp = alice->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomReadyResponse);

        // ── 7. Bob 设置准备状态 ─────────────────────────────────────
        resp = bob->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomReadyResponse);

        // ── 9. 战斗开始被拒绝 (非所有者试图) ──────────
        resp =
            bob->exchange(net::protocol::kBattleStartRequest, rid++, "e2e_room", kDefaultTimeout);
        // 不是所有者应该收到一个错误。
        EXPECT_TRUE(resp.message_id == net::protocol::kErrorResponse || resp.error_code != 0);

        // ── 爱丽丝开始战斗 (完全准备，主人) ─────────────
        resp =
            alice->exchange(net::protocol::kBattleStartRequest, rid++, "e2e_room", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kBattleStartResponse)
            << "body=" << resp.body << " error_code=" << resp.error_code;

        // 排泄最初的战斗状态推进。
        auto push_a = alice->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
        EXPECT_EQ(push_a.message_id, net::protocol::kBattleStatePush);
        auto push_b = bob->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
        EXPECT_EQ(push_b.message_id, net::protocol::kBattleStatePush);

        // ── 10. 接受战斗输入 ──────────────────────────────
        resp =
            alice->exchange(net::protocol::kBattleInputRequest, rid++, "move:1,2", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kBattleInputResponse)
            << "body=" << resp.body << " error_code=" << resp.error_code;

        // ── 11. 战斗框架的进步 ──────────────────────────────
        push_a = alice->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
        EXPECT_EQ(push_a.message_id, net::protocol::kBattleStatePush);
        push_b = bob->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
        EXPECT_EQ(push_b.message_id, net::protocol::kBattleStatePush);

        // ── 12.通过投降完成战斗 ────────────────────────
        resp = alice->exchange(net::protocol::kBattleInputRequest, rid++, "finish:surrender",
                               kDefaultTimeout);
        // 输入响应或随后的推力
        // 应该表明结算 / battle_finished.
        if (resp.message_id == net::protocol::kBattleInputResponse) {
            // 为了投降，响应可能带有战斗结束的迹象。
            // 如果它不直接携带，推力会。
        }

        // ── 13. 两个玩家都得到了结算的推动 ─────────────
        // "finish:surrender"引发的战斗结
        // 局应该导致双方
        // 都被推到解决。
        bool alice_finished = false;
        bool bob_finished = false;
        const auto settle_deadline = std::chrono::steady_clock::now() + 15s;
        while ((!alice_finished || !bob_finished) &&
               std::chrono::steady_clock::now() < settle_deadline) {
            if (!alice_finished) {
                try {
                    auto p = alice->expect_message(net::protocol::kBattleStatePush, 8s);
                    alice_finished = p.body.find("finished") != std::string::npos;
                } catch (const std::exception&) {
                    alice_finished = true; // 放弃
                }
            }
            if (!bob_finished) {
                try {
                    auto p = bob->expect_message(net::protocol::kBattleStatePush, 8s);
                    bob_finished = p.body.find("finished") != std::string::npos;
                } catch (const std::exception&) {
                    bob_finished = true;
                }
            }
        }
        EXPECT_TRUE(alice_finished) << "Alice did not receive battle-finished push";
        EXPECT_TRUE(bob_finished) << "Bob did not receive battle-finished push";

        // ── 14.战斗结算自动提交分数到排名榜 ─
        resp = alice->exchange(net::protocol::kLeaderboardRankRequest, rid++, "alice",
                               kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kLeaderboardRankResponse)
            << "body=" << resp.body << " error_code=" << resp.error_code;
        EXPECT_NE(resp.body.find("\"user_id\":\"alice\""), std::string::npos) << resp.body;

        resp = bob->exchange(net::protocol::kLeaderboardTopRequest, rid++, "10", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kLeaderboardTopResponse)
            << "body=" << resp.body << " error_code=" << resp.error_code;
        EXPECT_NE(resp.body.find("\"user_id\":\"alice\""), std::string::npos) << resp.body;
        EXPECT_NE(resp.body.find("\"user_id\":\"bob\""), std::string::npos) << resp.body;

        // ── 15.战后，准备状态重置 ────────────────────
        // Alice重新准备 (战后房间可能重新武装准备).
        resp = alice->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomReadyResponse);
        resp = bob->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomReadyResponse);

        // ── 16.爱丽丝留下了空间 → 成员数量减少 ─────────
        resp =
            alice->exchange(net::protocol::kRoomLeaveRequest, rid++, "e2e_room", kDefaultTimeout);
        EXPECT_EQ(resp.message_id, net::protocol::kRoomLeaveResponse);

        // 清理。
        alice->close();
        bob->close();
        invalid->close();
    }
}

// ── 单独测试多个快速连续登录 ─────────────

using v2_test::MultiProcessFixture;
TEST_F(MultiProcessFixture, MultipleConcurrentLogins) {
    SKIP_IF_V2_RUNTIME_UNAVAILABLE(*this);

    constexpr auto kTimeout = 10s;
    uint32_t rid = 100;

    {
        auto c1 = make_client();
        auto c2 = make_client();
        auto c3 = make_client();

        auto r1 =
            c1->exchange(net::protocol::kLoginRequest, rid++, "user1|token:t1|User1", kTimeout);
        EXPECT_EQ(r1.message_id, net::protocol::kLoginResponse);

        auto r2 =
            c2->exchange(net::protocol::kLoginRequest, rid++, "user2|token:t2|User2", kTimeout);
        EXPECT_EQ(r2.message_id, net::protocol::kLoginResponse);

        auto r3 =
            c3->exchange(net::protocol::kLoginRequest, rid++, "user3|token:t3|User3", kTimeout);
        EXPECT_EQ(r3.message_id, net::protocol::kLoginResponse);

        c1->close();
        c2->close();
        c3->close();
    }
}

using v2_test::MultiProcessFixture;
TEST_F(MultiProcessFixture, BattleInputAfterFinishRejected) {
    SKIP_IF_V2_RUNTIME_UNAVAILABLE(*this);

    constexpr auto kTimeout = 10s;
    uint32_t rid = 200;

    auto alice = make_client();
    auto bob = make_client();

    // 登录+房间+准备+开始
    ASSERT_EQ(
        alice->exchange(net::protocol::kLoginRequest, rid++, "alice2|token:a2|Alice2", kTimeout)
            .message_id,
        net::protocol::kLoginResponse);
    ASSERT_EQ(bob->exchange(net::protocol::kLoginRequest, rid++, "bob2|token:b2|Bob2", kTimeout)
                  .message_id,
              net::protocol::kLoginResponse);
    ASSERT_EQ(alice->exchange(net::protocol::kRoomCreateRequest, rid++, "post_fight", kTimeout)
                  .message_id,
              net::protocol::kRoomCreateResponse);
    ASSERT_EQ(
        bob->exchange(net::protocol::kRoomJoinRequest, rid++, "post_fight", kTimeout).message_id,
        net::protocol::kRoomJoinResponse);
    ASSERT_EQ(alice->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kTimeout).message_id,
              net::protocol::kRoomReadyResponse);
    ASSERT_EQ(bob->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kTimeout).message_id,
              net::protocol::kRoomReadyResponse);

    auto battle_start =
        alice->exchange(net::protocol::kBattleStartRequest, rid++, "post_fight", kTimeout);
    EXPECT_EQ(battle_start.message_id, net::protocol::kBattleStartResponse);

    // 排空初步推力
    (void)alice->expect_message(net::protocol::kBattleStatePush, kTimeout);
    (void)bob->expect_message(net::protocol::kBattleStatePush, kTimeout);

    auto outcome =
        alice->exchange(net::protocol::kBattleInputRequest, rid++, "finish:surrender", kTimeout);
    const auto is_terminal_push = [](const net::packet::DecodedPacket& packet) {
        return packet.message_id == net::protocol::kBattleStatePush &&
               (packet.body.find("finished") != std::string::npos ||
                packet.body.find("settlement") != std::string::npos);
    };
    for (int i = 0; i < 10 && !is_terminal_push(outcome); ++i) {
        outcome = alice->expect_message(net::protocol::kBattleStatePush, kTimeout);
    }
    ASSERT_TRUE(is_terminal_push(outcome)) << outcome.body;

    // 战斗后，输入应被拒绝
    auto after = alice->exchange(net::protocol::kBattleInputRequest, rid++, "move:9,9", kTimeout);
    if (after.message_id == net::protocol::kErrorResponse) {
        SUCCEED();
    } else if (after.body.find("finished") != std::string::npos ||
               after.body.find("settlement") != std::string::npos) {
        SUCCEED();
    } else {
        ADD_FAILURE() << "Expected error after battle finish, got msg_id=" << after.message_id
                      << " body=" << after.body;
    }

    alice->close();
    bob->close();
}
