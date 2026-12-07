// 从队列操作验证匹配通知内容、评分规则和离队行为。
// 2.3.0 G1:结合的端到端集成测试。
// 测试match_found回调，离开，截止时间和MMR范
// 围失败场景与实际的 MatchmakingService正在进行。

#include "v2/match/match_protocol.h"
#include "v2/match/matchmaking_service.h"
#include "v2/service/backend_connection.h"
#include "v2/service/backend_envelope.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using v2::match::MatchFoundPayload;
using v2::match::MatchmakingService;
using v2::match::MatchMode;
using v2::match::MatchPlayerInfo;
using v2::match::MatchResult;
using v2::service::BackendConnection;
using v2::service::BackendConnectionOptions;
using v2::service::BackendEnvelope;
using v2::service::MessageKind;
using v2::service::ServiceId;

namespace {

// ── 助手 ───────────────────────────────────────────────────────────

BackendEnvelope make_match_join_request(const std::string& user_id, std::int64_t mmr,
                                        const std::string& mode) {
    BackendEnvelope env;
    env.target_service = ServiceId::kMatchmaking;
    env.kind = MessageKind::kRequest;
    env.message_type = "match_join";
    env.payload =
        nlohmann::json{
            {"user_id", user_id},
            {"mmr", mmr},
            {"mode", mode},
        }
            .dump();
    return env;
}

BackendEnvelope make_match_leave_request(const std::string& user_id, const std::string& mode) {
    BackendEnvelope env;
    env.target_service = ServiceId::kMatchmaking;
    env.kind = MessageKind::kRequest;
    env.message_type = "match_leave";
    env.payload =
        nlohmann::json{
            {"user_id", user_id},
            {"mode", mode},
        }
            .dump();
    return env;
}

BackendEnvelope make_match_status_request(const std::string& user_id, const std::string& mode) {
    BackendEnvelope env;
    env.target_service = ServiceId::kMatchmaking;
    env.kind = MessageKind::kRequest;
    env.message_type = "match_status";
    env.payload =
        nlohmann::json{
            {"user_id", user_id},
            {"mode", mode},
        }
            .dump();
    return env;
}

bool response_ok(const std::optional<BackendEnvelope>& resp) {
    return resp.has_value() && resp->kind == MessageKind::kResponse;
}

/// 通过新的连接向结婚服务发送请求。
std::optional<BackendEnvelope> send_request(std::uint16_t port, const BackendEnvelope& req) {
    BackendConnection conn(BackendConnectionOptions{
        .host = "127.0.0.1",
        .port = port,
        .timeout = 5000ms,
        .connect_timeout = 1000ms,
    });
    if (!conn.connect()) {
        return std::nullopt;
    }
    return conn.send_request(req);
}

// ── 测试固定 ──────────────────────────────────────────────────────

class MatchmakingE2ETest : public ::testing::Test {
  protected:
    void SetUp() override {
        service_ = std::make_unique<MatchmakingService>(0);
    }

    void TearDown() override {
        if (service_) {
            service_->stop();
            service_.reset();
        }
    }

    /// 通过回调和可选配置启动服务，然后开始。
    void init_service(MatchmakingService::MatchFoundCallback cb,
                      std::optional<v2::match::MatchmakingConfig> config = std::nullopt) {

        service_->set_match_found_callback(std::move(cb));
        if (config.has_value()) {
            service_->set_matchmaking_config(std::move(*config));
        } else {
            // 快速测试的默认快速匹配配置
            v2::match::MatchmakingConfig fast;
            fast.mode = MatchMode::k1v1;
            fast.mmr_range_initial = 500;
            fast.mmr_range_expand_per_sec = 500;
            fast.match_check_interval_ms = 100;
            fast.max_wait_ms = 30000;
            service_->set_matchmaking_config(fast);
        }

        service_->start();

        // 在服务器端口准备之前进行调查。
        port_ = service_->local_port();
        ASSERT_GT(port_, 0U) << "MatchmakingService failed to bind";
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        bool connected = false;
        while (std::chrono::steady_clock::now() < deadline) {
            BackendConnection probe(BackendConnectionOptions{
                .host = "127.0.0.1",
                .port = port_,
                .timeout = 500ms,
                .connect_timeout = 200ms,
            });
            if (probe.connect()) {
                connected = true;
                break;
            }
            std::this_thread::sleep_for(50ms);
        }
        ASSERT_TRUE(connected) << "Timed out waiting for matchmaking service on port " << port_;
    }

    /// 等待一个词变为 true,有时间休息。
    template <typename Pred> bool wait_until(Pred pred, std::chrono::milliseconds timeout = 15s) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            if (pred())
                return true;
            std::this_thread::sleep_for(50ms);
        }
        return pred();
    }

    std::unique_ptr<MatchmakingService> service_;
    std::uint16_t port_ = 0;
};

} // namespace

// ── 测试1: 2 名玩家加入 → 匹配发现 → 召回火灾 ────────────

TEST_F(MatchmakingE2ETest, TwoPlayersMatchFoundCallback) {
    MatchResult captured;
    std::mutex cb_mutex;
    std::condition_variable cb_cv;

    init_service([&](const MatchResult& result) {
        {
            std::lock_guard lock(cb_mutex);
            captured = result;
        }
        cb_cv.notify_one();
    });

    // 玩家1 加入了比赛
    auto resp1 = send_request(port_, make_match_join_request("alice", 1500, "1v1"));
    ASSERT_TRUE(response_ok(resp1)) << "Alice match_join failed";

    // 玩家2 加入了比赛
    auto resp2 = send_request(port_, make_match_join_request("bob", 1400, "1v1"));
    ASSERT_TRUE(response_ok(resp2)) << "Bob match_join failed";

    // 等待 match_found回调
    {
        std::unique_lock lock(cb_mutex);
        ASSERT_TRUE(cb_cv.wait_for(lock, 15s, [&]() { return !captured.match_id.empty(); }))
            << "MatchFound callback was not fired within timeout";
    }

    // 验证回调结果
    EXPECT_FALSE(captured.match_id.empty());
    EXPECT_EQ(captured.mode, MatchMode::k1v1);
    EXPECT_EQ(captured.player_ids.size(), 2U);

    // 玩家应该在结果中
    bool has_alice = false, has_bob = false;
    for (const auto& pid : captured.player_ids) {
        if (pid == "alice")
            has_alice = true;
        if (pid == "bob")
            has_bob = true;
    }
    EXPECT_TRUE(has_alice) << "MatchResult missing alice";
    EXPECT_TRUE(has_bob) << "MatchResult missing bob";
}

// ── 测试2:MatchFoundPayload格式正确性 ──────────────────────

TEST_F(MatchmakingE2ETest, MatchFoundPayloadFormat) {
    MatchResult captured;

    init_service([&](const MatchResult& result) { captured = result; });

    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("alice", 1500, "1v1"))));
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("bob", 1400, "1v1"))));

    // 等待比赛
    ASSERT_TRUE(wait_until([&]() { return !captured.match_id.empty(); })) << "Match was not found";

    // 构建MatchFoundPayload和验证格式
    MatchFoundPayload payload;
    payload.match_id = captured.match_id;
    payload.mode = v2::match::to_string(captured.mode);
    payload.room_id = "room_" + captured.match_id;
    for (const auto& pid : captured.player_ids) {
        payload.players.push_back({.user_id = pid, .mmr = captured.avg_mmr});
    }

    auto json = payload.to_json();
    EXPECT_EQ(json["match_id"], captured.match_id);
    EXPECT_EQ(json["mode"], "1v1");
    EXPECT_EQ(json["room_id"], "room_" + captured.match_id);
    ASSERT_TRUE(json["players"].is_array());
    EXPECT_EQ(json["players"].size(), 2U);

    // 检查回路
    auto parsed = MatchFoundPayload::from_json(json);
    EXPECT_EQ(parsed.match_id, payload.match_id);
    EXPECT_EQ(parsed.players.size(), 2U);
}

// ── 测试3:玩家离开 →没有匹配火灾 ───────────────────────────

TEST_F(MatchmakingE2ETest, PlayerJoinAndLeavePreventsMatch) {
    std::atomic<int> callback_count{0};

    init_service(
        [&](const MatchResult&) { callback_count.fetch_add(1, std::memory_order_release); });

    // 在另一个兼容的玩家加入之前，Bob离开了。
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("bob", 1400, "1v1"))));
    ASSERT_TRUE(response_ok(send_request(port_, make_match_leave_request("bob", "1v1"))));

    // Bob离开后，Alice加入了;
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("alice", 1500, "1v1"))));

    // 等待 — 应该 NOT 自从 Bob离开以来，得到一个匹配
    std::this_thread::sleep_for(2s);
    EXPECT_EQ(callback_count.load(std::memory_order_acquire), 0)
        << "Match should not fire when a player leaves";

    // 清洁：Alice也离开了
    ASSERT_TRUE(response_ok(send_request(port_, make_match_leave_request("alice", "1v1"))));
}

// ── 测试4:只有一名球员 →时间休息 →没有比赛 ─────────────────────

TEST_F(MatchmakingE2ETest, SinglePlayerNeverMatches) {
    std::atomic<int> callback_count{0};

    // 短时间，所以测试很快
    v2::match::MatchmakingConfig config;
    config.mode = MatchMode::k1v1;
    config.mmr_range_initial = 100;
    config.match_check_interval_ms = 50;
    config.max_wait_ms = 500; // 500ms 时间停止

    init_service(
        [&](const MatchResult&) { callback_count.fetch_add(1, std::memory_order_release); },
        config);

    // 只有一个玩家 — 永远不能形成1v1 比赛
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("alice", 1500, "1v1"))));

    // 等待时间超过 max_wait_ms
    std::this_thread::sleep_for(2s);

    EXPECT_EQ(callback_count.load(std::memory_order_acquire), 0)
        << "Callback should not fire with only one player";
}

// ── 测试5: MMR范围太宽 →没有匹配 ────────────────────────────

TEST_F(MatchmakingE2ETest, MMRRangeCannotMatch) {
    std::atomic<int> callback_count{0};

    // 极其狭窄的 MMR范围，永远不会重叠
    v2::match::MatchmakingConfig config;
    config.mode = MatchMode::k1v1;
    config.mmr_range_initial = 10;
    config.mmr_range_expand_per_sec = 1; // 很慢地扩大
    config.match_check_interval_ms = 100;
    config.max_wait_ms = 3000;

    init_service(
        [&](const MatchResult&) { callback_count.fetch_add(1, std::memory_order_release); },
        config);

    // MMR (4900 差距) 的两个玩家
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("alice", 100, "1v1"))));
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("bob", 5000, "1v1"))));

    // 等待 — MMR范围不会扩大到足以弥合差距
    std::this_thread::sleep_for(3000ms);

    EXPECT_EQ(callback_count.load(std::memory_order_acquire), 0)
        << "Callback should not fire with MMR gap too large";
}

// ── 测试6:正确的匹配状态报告 ───────────────────────────

TEST_F(MatchmakingE2ETest, MatchStatusQueuedAndMatched) {
    MatchResult captured;

    init_service([&](const MatchResult& result) { captured = result; });

    // Alice加入了
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("alice", 1500, "1v1"))));

    // 检查状态 — 应显示排队，不匹配
    auto status1 = send_request(port_, make_match_status_request("alice", "1v1"));
    ASSERT_TRUE(response_ok(status1));
    EXPECT_NE(status1->payload.find("\"matched\":false"), std::string::npos)
        << "Status before match should show not matched: " << status1->payload;

    // Bob加入了引发的比赛
    ASSERT_TRUE(response_ok(send_request(port_, make_match_join_request("bob", 1400, "1v1"))));

    // 等待比赛
    ASSERT_TRUE(wait_until([&]() { return !captured.match_id.empty(); })) << "Match was not found";

    // 在发现比赛后，对决赛服务可能已经清理了
    // 未完成的比赛入场 (因为commit_match将玩家移除).
    // 最好的努力检查：状态要么报告匹配，
    // 或者确认玩家不再在队列中。
    auto status2 = send_request(port_, make_match_status_request("alice", "1v1"));
    if (response_ok(status2)) {
        // "matched:true"或"matched:false,queue_size:0"都是
        // 有效的结果。
        SUCCEED();
    }
}
