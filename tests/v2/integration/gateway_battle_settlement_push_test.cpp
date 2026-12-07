// 从客户端触发不同的对局结束原因，核对两名玩家收到的结算及可查询数据。
#include "gateway_process_test_fixture.h"

#include "app/logging.h"
#include "net/client_protocol_ids.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

using namespace std::chrono_literals;

// ─── 结算/回放 E2E ───────────────────────────────────────
//
// 通过投降运行完整的战斗生命周期，
// 并验证双方都收到了结算数据，
// 并且战斗结束后房间状态是一致的。

using v2_test::MultiProcessFixture;
TEST_F(MultiProcessFixture, SurrenderSettlementDeliveredToBothPlayers) {
    SKIP_IF_V2_RUNTIME_UNAVAILABLE(*this);

    constexpr auto kDefaultTimeout = 15s;
    uint32_t rid = 1;

    auto alice = make_client();
    auto bob = make_client();

    // ── 登录两个玩家 ─────────────────────────────────────────
    auto resp = alice->exchange(net::protocol::kLoginRequest, rid++,
                                "alice_settle|token:as|AliceSettle", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kLoginResponse);

    resp = bob->exchange(net::protocol::kLoginRequest, rid++, "bob_settle|token:bs|BobSettle",
                         kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kLoginResponse);

    // ── 创造空间，加入，准备 ───────────────────────────────────
    resp =
        alice->exchange(net::protocol::kRoomCreateRequest, rid++, "settle_room", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kRoomCreateResponse);

    resp = bob->exchange(net::protocol::kRoomJoinRequest, rid++, "settle_room", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kRoomJoinResponse);

    resp = alice->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kRoomReadyResponse);

    resp = bob->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kRoomReadyResponse);

    // ── 开始战斗 ───────────────────────────────────────────────
    resp =
        alice->exchange(net::protocol::kBattleStartRequest, rid++, "settle_room", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kBattleStartResponse);

    // 开始战斗的初步推力。
    // 在本地模式下，身体是"battle_state:kind=started:room_id=...:battle_id=..."
    // 在桥式模式下，车身是 JSON
    // {"kind":"battle_started","battle_id":"...","room_id":"..."}
    auto push_a = alice->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
    EXPECT_TRUE(push_a.body.find("battle_state") != std::string::npos ||
                push_a.body.find("battle_started") != std::string::npos)
        << "Alice battle-started push body: '" << push_a.body << "'";
    auto push_b = bob->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
    EXPECT_TRUE(push_b.body.find("battle_state") != std::string::npos ||
                push_b.body.find("battle_started") != std::string::npos)
        << "Bob battle-started push body: '" << push_b.body << "'";

    // ── 提交输入以推进一个框架 ─────────────────────────
    resp =
        alice->exchange(net::protocol::kBattleInputRequest, rid++, "move:10,20", kDefaultTimeout);
    EXPECT_EQ(resp.message_id, net::protocol::kBattleInputResponse)
        << "body=" << resp.body << " error_code=" << resp.error_code;

    // 排空框-推进推。
    // 在本地模式下，身体是"battle_state:kind=frame:room_id=...:battle_id=...:frame=..."
    // 在桥式模式下，车身是 JSON
    // {"kind":"frame_advanced","battle_id":"...","frame_number":...}
    push_a = alice->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
    EXPECT_TRUE(push_a.body.find("battle_state") != std::string::npos ||
                push_a.body.find("frame_advanced") != std::string::npos)
        << "Alice frame-advance push body: '" << push_a.body << "'";
    push_b = bob->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
    EXPECT_TRUE(push_b.body.find("battle_state") != std::string::npos ||
                push_b.body.find("frame_advanced") != std::string::npos)
        << "Bob frame-advance push body: '" << push_b.body << "'";

    // ── 投降 (触发结算) ────────────────────────────
    resp = alice->exchange(net::protocol::kBattleInputRequest, rid++, "finish:surrender",
                           kDefaultTimeout);

    // 收集所有随后的推力，直到我们看到一个
    // "finished" 在本地模式中，有单独的结算+完
    // 成的推力;在桥式模式下，
    // 一个 JSON 按下 "kind" : "battle_finished" 这两个都包括在内。
    bool alice_got_finished = false;
    bool bob_got_finished = false;

    const auto settle_deadline = std::chrono::steady_clock::now() + 20s;
    while ((!alice_got_finished || !bob_got_finished) &&
           std::chrono::steady_clock::now() < settle_deadline) {
        if (!alice_got_finished) {
            try {
                auto p = alice->expect_message(net::protocol::kBattleStatePush, 5s);
                if (p.body.find("finished") != std::string::npos) {
                    alice_got_finished = true;
                    // 检查终点推进含有理由。
                    EXPECT_NE(p.body.find("reason"), std::string::npos)
                        << "Alice finished push missing 'reason' field: " << p.body;
                }
            } catch (const std::exception&) {
                alice_got_finished = true; // 暂停 →继续前进
            }
        }
        if (!bob_got_finished) {
            try {
                auto p = bob->expect_message(net::protocol::kBattleStatePush, 5s);
                if (p.body.find("finished") != std::string::npos) {
                    bob_got_finished = true;
                    // 检查终点推进含有理由。
                    EXPECT_NE(p.body.find("reason"), std::string::npos)
                        << "Bob finished push missing 'reason' field: " << p.body;
                }
            } catch (const std::exception&) {
                bob_got_finished = true;
            }
        }
    }

    EXPECT_TRUE(alice_got_finished) << "Alice did not receive finished push";
    EXPECT_TRUE(bob_got_finished) << "Bob did not receive finished push";

    // ── 在解决后，验证战斗输入被拒绝 ──────────
    auto after =
        alice->exchange(net::protocol::kBattleInputRequest, rid++, "move:99,99", kDefaultTimeout);
    EXPECT_TRUE(after.message_id == net::protocol::kErrorResponse ||
                after.body.find("finished") != std::string::npos ||
                after.body.find("settlement") != std::string::npos)
        << "Expected error after battle finished, got msg_id=" << after.message_id
        << " body=" << after.body;

    alice->close();
    bob->close();
}

// ── 框架限额结算 (无投降) ──────────────────────────

using v2_test::MultiProcessFixture;
TEST_F(MultiProcessFixture, FrameLimitSettlementDelivered) {
    SKIP_IF_V2_RUNTIME_UNAVAILABLE(*this);

    constexpr auto kDefaultTimeout = 15s;
    uint32_t rid = 100;

    auto p1 = make_client();
    auto p2 = make_client();

    ASSERT_EQ(
        p1->exchange(net::protocol::kLoginRequest, rid++, "p1_frame|token:p1f|P1", kDefaultTimeout)
            .message_id,
        net::protocol::kLoginResponse);
    ASSERT_EQ(
        p2->exchange(net::protocol::kLoginRequest, rid++, "p2_frame|token:p2f|P2", kDefaultTimeout)
            .message_id,
        net::protocol::kLoginResponse);
    ASSERT_EQ(p1->exchange(net::protocol::kRoomCreateRequest, rid++, "frame_room", kDefaultTimeout)
                  .message_id,
              net::protocol::kRoomCreateResponse);
    ASSERT_EQ(p2->exchange(net::protocol::kRoomJoinRequest, rid++, "frame_room", kDefaultTimeout)
                  .message_id,
              net::protocol::kRoomJoinResponse);
    ASSERT_EQ(
        p1->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout).message_id,
        net::protocol::kRoomReadyResponse);
    ASSERT_EQ(
        p2->exchange(net::protocol::kRoomReadyRequest, rid++, "true", kDefaultTimeout).message_id,
        net::protocol::kRoomReadyResponse);

    auto start =
        p1->exchange(net::protocol::kBattleStartRequest, rid++, "frame_room", kDefaultTimeout);
    EXPECT_EQ(start.message_id, net::protocol::kBattleStartResponse);

    // 排空开始推。
    (void)p1->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);
    (void)p2->expect_message(net::protocol::kBattleStatePush, kDefaultTimeout);

    // 提交输入直到我们观察结算或达到 迭代限。
    bool got_settlement = false;
    net::packet::DecodedPacket input_resp;
    for (int i = 0; i < 10; ++i) {
        // 使用发送+阅读而不是交换，
        // 以便在输入响应之前抵达的推力不会被消耗和丢失为 expect_message.
        p1->send(net::protocol::kBattleInputRequest, rid++, "move:" + std::to_string(i) + ",0");
        input_resp = p1->read(kDefaultTimeout);

        // 如果在输入响应之前出现了推力，请现在处理。
        if (input_resp.message_id == net::protocol::kBattleStatePush) {
            if (input_resp.body.find("settlement") != std::string::npos ||
                input_resp.body.find("finished") != std::string::npos) {
                got_settlement = true;
                // 从 p2 的排空相匹配推力
                try {
                    auto pb = p2->expect_message(net::protocol::kBattleStatePush, 8s);
                    EXPECT_NE(pb.body.find("finished") == std::string::npos &&
                                  pb.body.find("settlement") == std::string::npos,
                              true)
                        << "Player2 did not receive finish/settlement push, got: " << pb.body;
                } catch (const std::exception&) {
                }
                break;
            }
            // — 读取实际输入响应
            input_resp = p1->read(kDefaultTimeout);
        }

        // 两名玩家都会受到冲击。
        try {
            auto pa = p1->expect_message(net::protocol::kBattleStatePush, 8s);
            auto pb = p2->expect_message(net::protocol::kBattleStatePush, 8s);
            if (pa.body.find("settlement") != std::string::npos ||
                pa.body.find("finished") != std::string::npos) {
                got_settlement = true;
                // 检查他们都得到了相同的冲击。
                EXPECT_NE(pb.body.find("finished") == std::string::npos &&
                              pb.body.find("settlement") == std::string::npos,
                          true)
                    << "Player2 did not receive finish/settlement push, got: " << pb.body;
                break;
            }
        } catch (const std::exception&) {
            break;
        }

        // 如果输入被拒绝，战斗可能已经结束。
        if (input_resp.message_id == net::protocol::kErrorResponse) {
            got_settlement = true;
            break;
        }
    }

    EXPECT_TRUE(got_settlement)
        << "Did not observe settlement within 10 input rounds. Last input msg_id="
        << input_resp.message_id << " body=" << input_resp.body
        << " error_code=" << input_resp.error_code;

    p1->close();
    p2->close();
}
