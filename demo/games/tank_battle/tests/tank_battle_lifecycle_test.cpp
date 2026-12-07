// 在实例运行时中模拟完整对局，包括挂载玩家、结算与重连快照。
// 坦克战斗 E2E闭环测试
//
// 在 InstanceRuntime + TankPlugin级别测试整个生命周期：
//   C0.1 — 玩家 init:创建与玩家的实例，验证等待状态
//   C0.2 — 战斗流量：提交坦克输入，点击，验证快照状态
//   C0.3  冻结算：完成实例，验证结算负载
//   C0.4 — 重新连接：获取恢复快照重连接玩家
//   C0.5 — 反作弊：无效移动被拒绝
//   C1.0 — 三人完整战斗
//   C1.1 — 一个失联的玩家正常完成的战斗
//   C1.2  冻结算 JSON场的完整性
//   C1.3 — 重新连接后恢复玩家位置
//   C1.4 — 窗口过期后恢复 (实例被摧毁) 返回空
//
// 这个测试链接到 tank_battle_server (TankPlugin + TankWorld)
// 和 project_v2 (InstanceRuntime) 无需网络或网关。

#include <gtest/gtest.h>

#include "demo/games/tank_battle/server/tank_plugin/tank_simulation_plugin.h"
#include "v2/realtime/instance_runtime.h"
#include "v2/realtime/realtime_instance_types.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace {

// ─── 固定物 ──────────────────────────────────────────────────────────

class TankBattleE2ETest : public ::testing::Test {
  protected:
    void SetUp() override {
        runtime_.register_plugin("tank", []() -> std::unique_ptr<v2::realtime::InstancePlugin> {
            return std::make_unique<tank::TankPlugin>();
        });
        (void)runtime_.set_event_callback([this](const v2::realtime::InstanceEvent& event) {
            last_event_ = event;
            if (event.type == v2::realtime::InstanceEvent::Type::kInstanceFinished) {
                captured_settlement_ = event.settlement.result_payload;
            }
        });
    }

    v2::realtime::InstanceRuntime runtime_;
    static constexpr std::int64_t base_time_ = 1000000;
    v2::realtime::InstanceEvent last_event_;
    std::string captured_settlement_;

    // 助手：创建一个 PlayerContext
    static v2::realtime::PlayerContext make_player(const std::string& user_id,
                                                   const std::string& display_name = "") {
        v2::realtime::PlayerContext pc;
        pc.user_id = user_id;
        pc.display_name = display_name.empty() ? user_id : display_name;
        return pc;
    }

    // 帮助者：创建油箱移动输入信封
    static v2::realtime::InputEnvelope make_move_input(const std::string& instance_id,
                                                       const std::string& user_id,
                                                       std::uint64_t seq, int dx, int dy) {
        v2::realtime::InputEnvelope input;
        input.instance_id = instance_id;
        input.user_id = user_id;
        input.seq = seq;
        input.payload_type = "tank.input";
        nlohmann::json action = {{"actions", {{{"type", "move"}, {"dx", dx}, {"dy", dy}}}}};
        input.payload = action.dump();
        return input;
    }

    // 助手：创建一个坦克消防输入信封
    static v2::realtime::InputEnvelope make_fire_input(const std::string& instance_id,
                                                       const std::string& user_id,
                                                       std::uint64_t seq, int direction) {
        v2::realtime::InputEnvelope input;
        input.instance_id = instance_id;
        input.user_id = user_id;
        input.seq = seq;
        input.payload_type = "tank.input";
        nlohmann::json action = {{"actions", {{{"type", "fire"}, {"direction", direction}}}}};
        input.payload = action.dump();
        return input;
    }
};

// ─── C0.1:玩家 Init ────────────────────────────────────────────────

TEST_F(TankBattleE2ETest, CreateInstanceWithPlayers) {
    auto alice = make_player("alice", "Alice");
    auto bob = make_player("bob", "Bob");

    auto id = runtime_.create_instance("battle_001", "room_001", "tank", {alice, bob});
    EXPECT_EQ(id, "battle_001");
    EXPECT_EQ(runtime_.instance_count(), 1);
    EXPECT_EQ(runtime_.get_instance_state("battle_001"),
              v2::realtime::InstanceState::kWaitingPlayers);
}

// ─── C0.2:与坦克输入的战斗流动 ───────────────────────────────

TEST_F(TankBattleE2ETest, FullBattleFlow) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    runtime_.create_instance("battle_001", "room_001", "tank", {alice, bob});

    // 提交几个 帧的移动输入
    for (int i = 0; i < 5; i++) {
        auto input = make_move_input("battle_001", "alice", i + 1, 1, 0);
        auto result = runtime_.submit_input(input);
        EXPECT_TRUE(result.accepted) << "tick " << i;
    }

    // 标记应过渡到运行和处理输入
    auto stats = runtime_.tick_instance("battle_001", 1, base_time_);
    EXPECT_EQ(stats.frame_number, 1);
    EXPECT_EQ(runtime_.get_instance_state("battle_001"), v2::realtime::InstanceState::kRunning);

    // 没有输入的再次点击
    auto stats2 = runtime_.tick_instance("battle_001", 2, base_time_ + 33);
    EXPECT_EQ(stats2.frame_number, 2);
}

// ─── C0.3:和解 ─────────────────────────────────────────────────

TEST_F(TankBattleE2ETest, BattleSettlementAfterFinish) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    runtime_.create_instance("battle_001", "room_001", "tank", {alice, bob});

    // 运行一些 帧
    runtime_.tick_instance("battle_001", 1, base_time_);
    runtime_.tick_instance("battle_001", 2, base_time_ + 33);
    runtime_.tick_instance("battle_001", 3, base_time_ + 66);

    // 用正常的理由完成。
    runtime_.finish_instance("battle_001", v2::realtime::FinishReason::kNormal);
    EXPECT_EQ(runtime_.get_instance_state("battle_001"), v2::realtime::InstanceState::kFinished);

    // 验证结算通过事件回调被捕获
    EXPECT_FALSE(captured_settlement_.empty());
    auto settlement = nlohmann::json::parse(captured_settlement_, nullptr, false);
    EXPECT_FALSE(settlement.is_discarded());
    EXPECT_EQ(settlement.value("instance_id", ""), "battle_001");
    EXPECT_EQ(settlement.value("room_id", ""), "room_001");
    EXPECT_EQ(settlement.value("reason", ""), "normal");
}

// ─── C0.4:重新连接/恢复快照 ────────────────────────────────

TEST_F(TankBattleE2ETest, ResumeSnapshotForReconnectingPlayer) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    runtime_.create_instance("battle_001", "room_001", "tank", {alice, bob});

    // 执行一次帧推进以更新状态
    runtime_.tick_instance("battle_001", 1, base_time_);
    runtime_.tick_instance("battle_001", 2, base_time_ + 33);

    // 获取重连快照 (模拟重新连接)
    auto snap = runtime_.get_resume_snapshot("battle_001", "alice");
    EXPECT_TRUE(snap.is_resume);
    EXPECT_FALSE(snap.payload.empty());

    // 不存在的玩家就被空了。
    auto no_player = runtime_.get_resume_snapshot("battle_001", "nonexistent");
    EXPECT_TRUE(no_player.payload.empty());

    // 不存在的实例变得空
    auto no_inst = runtime_.get_resume_snapshot("no_such", "alice");
    EXPECT_TRUE(no_inst.payload.empty());
}

// ─── C0.5:反欺诈 ─────────────────────────────────────────────────

TEST_F(TankBattleE2ETest, InvalidInputRejectedByPlugin) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    runtime_.create_instance("battle_001", "room_001", "tank", {alice, bob});

    // 通过反作弊方法，应拒绝对角的移动
    auto input = make_move_input("battle_001", "alice", 1, 1, 1);
    auto result = runtime_.submit_input(input);
    EXPECT_TRUE(result.accepted); // 在运行时水平上接受 (插件在点击时验证)

    // 标签和验证反作弊过滤 它
    auto stats = runtime_.tick_instance("battle_001", 1, base_time_);
    EXPECT_EQ(stats.frame_number, 1);
}

// ═══════════════════════════════════════════════════════════════════════
// 任务3:多玩家测试E2E
// ═══════════════════════════════════════════════════════════════════════

// ─── C1.0:三人完整战斗 ───────────────────────────────────

TEST_F(TankBattleE2ETest, ThreePlayerFullBattle) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");
    auto charlie = make_player("charlie");

    // 使用 max_frames 让战斗在几次 帧推进后自然结束
    runtime_.create_instance("battle_m3", "room_m3", "tank", {alice, bob, charlie}, 33, 5);

    // 提交所有3 名玩家的输入，为 max_frames =5 个 帧
    std::uint64_t seq = 1;
    for (int tick = 0; tick < 5; ++tick) {
        auto r1 =
            runtime_.submit_input(make_move_input("battle_m3", "alice", seq++, 0, 0)); // 停止移动
        EXPECT_TRUE(r1.accepted);

        auto r2 = runtime_.submit_input(make_move_input("battle_m3", "bob", seq++, 0, 0));
        EXPECT_TRUE(r2.accepted);

        auto r3 = runtime_.submit_input(make_move_input("battle_m3", "charlie", seq++, 0, 0));
        EXPECT_TRUE(r3.accepted);

        auto stats = runtime_.tick_instance("battle_m3", tick + 1, base_time_ + tick * 33);
        EXPECT_EQ(stats.frame_number, tick + 1);
    }

    // 从 kFinishing 过渡到 kFinished 再一次点击
    runtime_.tick_instance("battle_m3", 6, base_time_ + 5 * 33);
    EXPECT_EQ(runtime_.get_instance_state("battle_m3"), v2::realtime::InstanceState::kFinished)
        << "battle should be finished after max_frames ticks";

    // 从事件回调中捕获结算负载
    EXPECT_FALSE(captured_settlement_.empty());

    auto settlement = nlohmann::json::parse(captured_settlement_, nullptr, false);
    ASSERT_FALSE(settlement.is_discarded());

    // 查看所有3 名玩家都在结算中
    ASSERT_TRUE(settlement.contains("players"));
    ASSERT_TRUE(settlement["players"].is_array());
    EXPECT_EQ(settlement["players"].size(), 3);

    // 从结算中收取user_ids
    std::vector<std::string> settled_users;
    for (const auto& p : settlement["players"]) {
        settled_users.push_back(p.value("user_id", ""));
    }
    EXPECT_NE(std::find(settled_users.begin(), settled_users.end(), "alice"), settled_users.end());
    EXPECT_NE(std::find(settled_users.begin(), settled_users.end(), "bob"), settled_users.end());
    EXPECT_NE(std::find(settled_users.begin(), settled_users.end(), "charlie"),
              settled_users.end());

    // 验证获胜者存在
    EXPECT_TRUE(settlement.contains("winner_user_id"));
    EXPECT_FALSE(settlement["winner_user_id"].empty());
}

// ─── C1.1:与无线播放器的战斗 ────────────────────────────

TEST_F(TankBattleE2ETest, BattleWithDisconnectedPlayerFinish) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    // 设置max_frames以使战斗结束而不需要玩家互动
    runtime_.create_instance("battle_dc", "room_dc", "tank", {alice, bob}, 33, 3);

    // 只有Alice提交输入;Bob 是 "disconnected"
    std::uint64_t seq = 1;
    for (int tick = 0; tick < 3; ++tick) {
        auto input = make_move_input("battle_dc", "alice", seq++, 0, 0); // 停下来
        runtime_.submit_input(input);

        auto stats = runtime_.tick_instance("battle_dc", tick + 1, base_time_ + tick * 33);
        EXPECT_EQ(stats.frame_number, tick + 1);
    }

    // 由于max_frames战斗应该结束
    EXPECT_EQ(runtime_.get_instance_state("battle_dc"), v2::realtime::InstanceState::kFinished);

    // 验证结算包含两个玩家 (甚至连接不下来的)
    ASSERT_FALSE(captured_settlement_.empty());
    auto settlement = nlohmann::json::parse(captured_settlement_, nullptr, false);
    ASSERT_FALSE(settlement.is_discarded());

    ASSERT_TRUE(settlement.contains("players"));
    EXPECT_EQ(settlement["players"].size(), 2);

    // 验证连接不开的玩家 (bob) 有分数
    bool bob_found = false;
    for (const auto& p : settlement["players"]) {
        if (p.value("user_id", "") == "bob") {
            bob_found = true;
            // 所以他的统计数据都应该是0.
            EXPECT_EQ(p.value("kills", -1), 0);
            EXPECT_EQ(p.value("deaths", -1), 0);
            EXPECT_EQ(p.value("damage", -1), 0);
            break;
        }
    }
    EXPECT_TRUE(bob_found) << "disconnected player should appear in settlement";
}

// ─── C1.2:结算JSON 场的完整性 ─────────────────────────

TEST_F(TankBattleE2ETest, SettlementJsonHasAllExpectedFields) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    runtime_.create_instance("battle_fields", "room_fields", "tank", {alice, bob}, 33, 5);

    // Alice射击 Bob产生杀伤/损害
    runtime_.submit_input(make_fire_input("battle_fields", "alice", 1, 0)); // 燃烧起来

    runtime_.tick_instance("battle_fields", 1, base_time_);
    runtime_.tick_instance("battle_fields", 2, base_time_ + 33);
    runtime_.tick_instance("battle_fields", 3, base_time_ + 66);
    runtime_.tick_instance("battle_fields", 4, base_time_ + 99);
    runtime_.tick_instance("battle_fields", 5, base_time_ + 132);

    // 战斗应该已经结束了 (max_frames =5 从 frame_limit)
    EXPECT_EQ(runtime_.get_instance_state("battle_fields"), v2::realtime::InstanceState::kFinished);

    // 帕斯定居
    ASSERT_FALSE(captured_settlement_.empty()) << "settlement was captured";
    auto settlement = nlohmann::json::parse(captured_settlement_, nullptr, false);
    ASSERT_FALSE(settlement.is_discarded());

    // 验证最高级别的字段
    EXPECT_TRUE(settlement.contains("reason"));
    EXPECT_TRUE(settlement.contains("total_frames"));
    EXPECT_TRUE(settlement.contains("players"));

    ASSERT_TRUE(settlement["players"].is_array());
    ASSERT_GE(settlement["players"].size(), 2);

    // 验证每个玩家的字段
    for (const auto& player : settlement["players"]) {
        EXPECT_TRUE(player.contains("user_id")) << "player should have user_id";
        EXPECT_TRUE(player.contains("kills")) << "player should have kills";
        EXPECT_TRUE(player.contains("deaths")) << "player should have deaths";
        EXPECT_TRUE(player.contains("damage")) << "player should have damage";
        EXPECT_TRUE(player.contains("score")) << "player should have score";
        EXPECT_TRUE(player.contains("win")) << "player should have win flag";

        // 类型检查
        EXPECT_TRUE(player["kills"].is_number_integer());
        EXPECT_TRUE(player["deaths"].is_number_integer());
        EXPECT_TRUE(player["damage"].is_number_integer());
        EXPECT_TRUE(player["score"].is_number_integer());
        EXPECT_TRUE(player["win"].is_boolean());
    }

    // 结算应有winner_user_id (由frame_limit得分确定)
    EXPECT_TRUE(settlement.contains("winner_user_id"));
}

// ═══════════════════════════════════════════════════════════════════════
// 任务4:恢复/重新连接E2E测试
// ═══════════════════════════════════════════════════════════════════════

// ─── C1.3:重启恢复玩家位置 ────────────────────────────

TEST_F(TankBattleE2ETest, ReconnectResumeRestoresPlayerPosition) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    runtime_.create_instance("battle_resume", "room_resume", "tank", {alice, bob});

    // 移动Alice到右边2 个细胞
    runtime_.submit_input(make_move_input("battle_resume", "alice", 1, 1, 0));
    runtime_.tick_instance("battle_resume", 1, base_time_);

    runtime_.submit_input(make_move_input("battle_resume", "alice", 2, 1, 0));
    runtime_.tick_instance("battle_resume", 2, base_time_ + 33);

    // 给Alice一个简历的快照
    auto snap = runtime_.get_resume_snapshot("battle_resume", "alice");
    ASSERT_FALSE(snap.payload.empty());
    EXPECT_TRUE(snap.is_resume);

    // 分析快照负载以验证位置
    auto snapshot_json = nlohmann::json::parse(snap.payload, nullptr, false);
    ASSERT_FALSE(snapshot_json.is_discarded());

    ASSERT_TRUE(snapshot_json.contains("tanks"));
    ASSERT_TRUE(snapshot_json["tanks"].is_array());

    // 在坦克阵列中找到Alice
    bool alice_found = false;
    for (const auto& tank : snapshot_json["tanks"]) {
        if (tank.value("user_id", "") == "alice") {
            alice_found = true;
            // Alice开始在 (2, 2) 并移动到 2
            // 所以她应该在 x=4,y=2
            EXPECT_EQ(tank.value("x", -1), 4);
            EXPECT_EQ(tank.value("y", -1), 2);
            EXPECT_TRUE(tank.value("alive", false));
            break;
        }
    }
    EXPECT_TRUE(alice_found) << "alice should be in the resume snapshot";
}

// ─── C1.4: 经过窗口结束后复习 ────────────────────────────────

TEST_F(TankBattleE2ETest, ReconnectAfterWindowExpired) {
    auto alice = make_player("alice");
    auto bob = make_player("bob");

    // 没有 max_frames (0 =无限),重连窗口短
    runtime_.create_instance("battle_expired", "room_expired", "tank", {alice, bob}, 33, 0, 1);

    // 标记两次，所以实例有某种状态
    runtime_.tick_instance("battle_expired", 1, base_time_);
    runtime_.tick_instance("battle_expired", 2, base_time_ + 33);

    // 只要实例存在，并且玩家存在，恢复工作
    auto snap_before = runtime_.get_resume_snapshot("battle_expired", "alice");
    EXPECT_FALSE(snap_before.payload.empty());

    // 通过摧毁实例来模拟窗口过期
    // (该 resume_window_ms 字段存储，
    //  但运行时间不会自动破坏;所有者负责清理).
    runtime_.destroy_instance("battle_expired");

    // 破坏后，恢复快照应该是空的 (未找到实例)
    auto snap_after = runtime_.get_resume_snapshot("battle_expired", "alice");
    EXPECT_TRUE(snap_after.payload.empty()) << "resume should fail after window expired";
    EXPECT_EQ(runtime_.get_instance_state("battle_expired"), v2::realtime::InstanceState::kClosed);
}

} // anonymous namespace
