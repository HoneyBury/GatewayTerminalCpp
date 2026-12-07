// 用实例运行时验证坦克插件的移动、战斗和快照事件。
#include <gtest/gtest.h>

#include "v2/battle/tank_battle_plugin.h"
#include "v2/realtime/instance_runtime.h"
#include "v2/realtime/realtime_instance_types.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace {

using nlohmann::json;

// ─── 工厂功能 ─────────────────────────────────────────────────

std::unique_ptr<v2::realtime::InstancePlugin> create_tank_battle_plugin() {
    return std::make_unique<v2::battle::TankBattlePlugin>();
}

// ─── 助手 ──────────────────────────────────────────────────────────

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

v2::realtime::PlayerContext make_player(const std::string& user_id) {
    v2::realtime::PlayerContext player;
    player.user_id = user_id;
    player.display_name = user_id;
    player.joined_at_ms = now_ms();
    return player;
}

v2::realtime::InputEnvelope make_input(const std::string& instance_id, const std::string& user_id,
                                       std::uint64_t seq, const std::string& payload) {
    v2::realtime::InputEnvelope input;
    input.instance_id = instance_id;
    input.user_id = user_id;
    input.seq = seq;
    input.payload_type = "tank.input";
    input.payload = payload;
    input.client_time_ms = now_ms();
    return input;
}

} // namespace

// ─── 测试 ────────────────────────────────────────────────────────────

TEST(TankBattlePluginTest, CreateInstanceWithTwoPlayers) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    auto p1 = make_player("alice");
    auto p2 = make_player("bob");

    auto id =
        runtime.create_instance("battle_001", "room_001", "tank_battle", {p1, p2}, 33, 100, 30000);
    EXPECT_EQ(id, "battle_001");
    EXPECT_EQ(runtime.instance_count(), 1);

    auto snap = runtime.list_instances();
    ASSERT_GE(snap.size(), 1);
    EXPECT_EQ(snap[0].instance_id, "battle_001");
    EXPECT_EQ(snap[0].player_count, 2);
}

TEST(TankBattlePluginTest, MoveInputUpdatesPosition) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    auto player = make_player("alice");
    runtime.create_instance("battle_001", "room_001", "tank_battle", {player}, 33, 100, 30000);

    // 在 MovementSystem 速度限制内提交移动输入 (最大曼哈顿 200)
    auto input = make_input("battle_001", "alice", 1, R"({"action":"move","x":50,"y":30})");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // 标记处理输入
    auto stats = runtime.tick_instance("battle_001", 1, now_ms());
    EXPECT_EQ(stats.frame_number, 1);
    EXPECT_EQ(stats.inputs_processed, 1);

    // 验证快照包含更新的位置
    ASSERT_TRUE(runtime.contains_instance("battle_001"));

    // 通过运行时创建插件的快照
    // 我们不能直接调用
    // build_snapshot,但get_resume_snapshot也调用build_resume_snapshot,其中包括位置状态
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    EXPECT_EQ(parsed["type"], "tank.snapshot");
    ASSERT_TRUE(parsed["players"].is_array());
    ASSERT_GE(parsed["players"].size(), 1);

    EXPECT_EQ(parsed["players"][0]["user_id"], "alice");
    EXPECT_EQ(parsed["players"][0]["x"], 50);
    EXPECT_EQ(parsed["players"][0]["y"], 30);
}

TEST(TankBattlePluginTest, AttackReducesHealth) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // 艾利斯袭击了 Bob
    auto input =
        make_input("battle_001", "alice", 1, R"({"action":"attack","target_user_id":"bob"})");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // 帧推进
    runtime.tick_instance("battle_001", 1, now_ms());

    // 查看 Bob 的健康状况。
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    ASSERT_TRUE(parsed["players"].is_array());

    // 找到 Bob 的入口
    bool found_bob = false;
    for (const auto& player : parsed["players"]) {
        if (player["user_id"] == "bob") {
            EXPECT_EQ(player["hp"].get<int>(), 90); // 100 - 10 损害
            EXPECT_EQ(player["max_hp"].get<int>(), 100);
            found_bob = true;
            break;
        }
    }
    EXPECT_TRUE(found_bob);
}

TEST(TankBattlePluginTest, SnapshotContainsPlayerState) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // 一次没有输入点击前进框架
    runtime.tick_instance("battle_001", 1, now_ms());

    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    EXPECT_EQ(parsed["type"], "tank.snapshot");
    EXPECT_TRUE(parsed["frame"].is_number());
    EXPECT_TRUE(parsed["players"].is_array());
    EXPECT_EQ(parsed["players"].size(), 2);

    // 每个玩家都应该需要一个字段。
    for (const auto& player : parsed["players"]) {
        EXPECT_TRUE(player.contains("user_id"));
        EXPECT_TRUE(player.contains("x"));
        EXPECT_TRUE(player.contains("y"));
        EXPECT_TRUE(player.contains("hp"));
        EXPECT_TRUE(player.contains("max_hp"));
        EXPECT_TRUE(player.contains("score"));
        EXPECT_TRUE(player.contains("online"));
    }
}

TEST(TankBattlePluginTest, SettlementReturnsScores) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 5,
                            30000); // max_frames = 5

    // 标记到框架限度 (运行时处理器的框架限制检查)
    for (std::uint32_t frame = 1; frame <= 5; ++frame) {
        runtime.tick_instance("battle_001", frame, now_ms());
    }

    // 经过框架限制，运行时应该触发完成
    auto state = runtime.get_instance_state("battle_001");
    EXPECT_EQ(state, v2::realtime::InstanceState::kFinished);

    // 检查解决方案是通过获得实例状态构建的
    // 通过回调发出结算;我们验证实例完成
    auto snapshots = runtime.list_instances();
    ASSERT_GE(snapshots.size(), 1);
    EXPECT_EQ(snapshots[0].state, v2::realtime::InstanceState::kFinished);
}

TEST(TankBattlePluginTest, SettlementResultPayload) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    // 通过回调事件捕获结算
    std::string captured_settlement_payload;
    (void)runtime.set_event_callback([&](const v2::realtime::InstanceEvent& event) {
        if (event.type == v2::realtime::InstanceEvent::Type::kInstanceFinished) {
            captured_settlement_payload = event.settlement.result_payload;
        }
    });

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 3, 30000);

    // 推进到帧数上限
    for (std::uint32_t frame = 1; frame <= 3; ++frame) {
        runtime.tick_instance("battle_001", frame, now_ms());
    }

    // 验证结算负载
    ASSERT_FALSE(captured_settlement_payload.empty());
    auto parsed = json::parse(captured_settlement_payload);
    EXPECT_EQ(parsed["type"], "tank.settlement");
    EXPECT_EQ(parsed["total_frames"].get<int>(), 3);
    ASSERT_TRUE(parsed["players"].is_array());
    EXPECT_EQ(parsed["players"].size(), 2);

    // 检查玩家的输入
    for (const auto& player : parsed["players"]) {
        EXPECT_TRUE(player.contains("user_id"));
        EXPECT_TRUE(player.contains("score"));
        EXPECT_TRUE(player.contains("winner"));
    }
}

TEST(TankBattlePluginTest, PlayerDeathTriggersFinish) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // Alice反复攻击 Bob.每次损伤10 个，
    // Bob 在第 10 帧耗尽生命值，期间也会攻击 Alice。
    // 由于cooldown_frames是0,每一个框架可以进行一次攻击。
    for (std::uint32_t frame = 1; frame <= 12; ++frame) {
        // 从Alice发送到 Bob的攻击
        auto input_a = make_input("battle_001", "alice", frame * 2,
                                  R"({"action":"attack","target_user_id":"bob"})");
        runtime.submit_input(input_a);

        // 提交攻击从 Bob到Alice
        auto input_b = make_input("battle_001", "bob", frame * 2 + 1,
                                  R"({"action":"attack","target_user_id":"alice"})");
        runtime.submit_input(input_b);

        auto stats = runtime.tick_instance("battle_001", frame, now_ms());

        // 在10 个点击之后，两个玩家都应该死去。
        if (stats.should_finish) {
            break;
        }
    }

    auto state = runtime.get_instance_state("battle_001");
    EXPECT_EQ(state, v2::realtime::InstanceState::kFinished);
}

TEST(TankBattlePluginTest, RejectInvalidMoveInput) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    auto player = make_player("alice");
    runtime.create_instance("battle_001", "room_001", "tank_battle", {player}, 33, 100, 30000);

    // 输入没有字段的移动应在运行时仍然被接受
    // 但在 ECS级别被拒绝 (位置不变)
    auto input = make_input("battle_001", "alice", 1,
                            R"({"action":"move"})"); // 没有 x,y 字段
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    runtime.tick_instance("battle_001", 1, now_ms());

    // 位置仍然应该是 (0,0) 因为 ECS无法处理移动
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    ASSERT_GE(parsed["players"].size(), 1);
    EXPECT_EQ(parsed["players"][0]["x"].get<int>(), 0);
    EXPECT_EQ(parsed["players"][0]["y"].get<int>(), 0);
}

TEST(TankBattlePluginTest, ResumeSnapshotContainsPlayerState) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // 执行一次帧推进以更新状态
    runtime.tick_instance("battle_001", 1, now_ms());

    // 给Alice一个简历的快照
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    EXPECT_TRUE(snap.is_resume);
    EXPECT_EQ(snap.payload_type, "tank.snapshot");
    EXPECT_GT(snap.frame_number, 0);
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    EXPECT_EQ(parsed["type"], "tank.snapshot");
    ASSERT_TRUE(parsed["players"].is_array());
    EXPECT_GE(parsed["players"].size(), 2);

    // 检查Alice的状态是否存在
    bool found_alice = false;
    for (const auto& player : parsed["players"]) {
        if (player["user_id"] == "alice") {
            EXPECT_TRUE(player.contains("x"));
            EXPECT_TRUE(player.contains("y"));
            EXPECT_TRUE(player.contains("hp"));
            EXPECT_TRUE(player.contains("score"));
            EXPECT_TRUE(player.contains("online"));
            found_alice = true;
            break;
        }
    }
    EXPECT_TRUE(found_alice);
}

TEST(TankBattlePluginTest, FinishInputTriggersSettlement) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    // 捕捉结算事件
    std::string captured_payload;
    (void)runtime.set_event_callback([&](const v2::realtime::InstanceEvent& event) {
        if (event.type == v2::realtime::InstanceEvent::Type::kInstanceFinished) {
            captured_payload = event.settlement.result_payload;
        }
    });

    runtime.create_instance("battle_001", "room_001", "tank_battle", {make_player("alice")}, 33,
                            100, 30000);

    // 提交完成行动
    auto input =
        make_input("battle_001", "alice", 1, R"({"action":"finish","reason":"surrender"})");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // 标签 — 应该处理完成和结束实例
    auto stats = runtime.tick_instance("battle_001", 1, now_ms());
    EXPECT_TRUE(stats.should_finish);
    EXPECT_EQ(stats.finish_reason, v2::realtime::FinishReason::kUserRequested);

    // 验证结算建立
    ASSERT_FALSE(captured_payload.empty());
    auto parsed = json::parse(captured_payload);
    EXPECT_EQ(parsed["type"], "tank.settlement");
    ASSERT_TRUE(parsed["players"].is_array());
    EXPECT_EQ(parsed["players"].size(), 1);
}

TEST(TankBattlePluginTest, PlayerLeaveMarksOffline) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // 摧毁 (模拟所有玩家离开)
    // 我们通过快照来测试离线标记

    // 为了进入运行状态
    runtime.tick_instance("battle_001", 1, now_ms());

    ASSERT_TRUE(runtime.detach_player("battle_001", "alice").applied);

    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    EXPECT_TRUE(snap.payload.empty());

    auto bob_snapshot = runtime.get_resume_snapshot("battle_001", "bob");
    ASSERT_FALSE(bob_snapshot.payload.empty());
    auto parsed = json::parse(bob_snapshot.payload);
    const auto alice =
        std::find_if(parsed["players"].begin(), parsed["players"].end(),
                     [](const auto& player) { return player["user_id"] == "alice"; });
    ASSERT_NE(alice, parsed["players"].end());
    EXPECT_FALSE((*alice)["online"].get<bool>());
}

TEST(TankBattlePluginTest, UnknownInputActionIsAccepted) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle", {make_player("alice")}, 33,
                            100, 30000);

    // 提交未知行动
    auto input = make_input("battle_001", "alice", 1, R"({"action":"dance","style":"tango"})");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // 帧推进记不应发生故障或导致问题
    EXPECT_NO_THROW(runtime.tick_instance("battle_001", 1, now_ms()));
}

TEST(TankBattlePluginTest, InvalidJsonPayloadIsHandled) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle", {make_player("alice")}, 33,
                            100, 30000);

    // 提交无效 JSON
    auto input = make_input("battle_001", "alice", 1, "not valid json");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // — 不应该崩溃
    EXPECT_NO_THROW(runtime.tick_instance("battle_001", 1, now_ms()));
}

TEST(TankBattlePluginTest, InputRejectedForNonExistentPlayer) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle", {make_player("alice")}, 33,
                            100, 30000);

    // 在实例中不存在的玩家中提交输入
    auto input = make_input("battle_001", "nonexistent", 1, R"({"action":"move","x":10,"y":20})");
    auto result = runtime.submit_input(input);
    // 运行时接受输入 (它进入队列)
    // 但插件在 on_input 处理过程中拒绝它
    // 运行时不暴露on_input拒绝状态到 submit_input
    // 所以我们验证输入在队列水平上被接受，
    // 但 tick 处理0 输入
    EXPECT_TRUE(result.accepted);

    auto stats = runtime.tick_instance("battle_001", 1, now_ms());
    // 插件拒绝了输入，
    // 所以它是 NOT 在 inputs_this_tick
    EXPECT_EQ(stats.inputs_processed, 0);
}

// --- 射击行动测试 ------------------------------------------------

TEST(TankBattlePluginTest, ShootProjectileSpawned) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // 甲壳虫射击波布(相同位置=即时到达)
    auto input =
        make_input("battle_001", "alice", 1, R"({"action":"shoot","target_user_id":"bob"})");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // 标记处理
    auto stats = runtime.tick_instance("battle_001", 1, now_ms());
    EXPECT_EQ(stats.frame_number, 1);
    EXPECT_EQ(stats.inputs_processed, 1);

    // 检查即时快照是否有效
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    EXPECT_EQ(parsed["type"], "tank.snapshot");
    ASSERT_TRUE(parsed["players"].is_array());
    ASSERT_EQ(parsed["players"].size(), 2);

    // 两个玩家都应该有有效状态
    for (const auto& player : parsed["players"]) {
        EXPECT_TRUE(player.contains("user_id"));
        EXPECT_TRUE(player.contains("x"));
        EXPECT_TRUE(player.contains("y"));
        EXPECT_TRUE(player.contains("hp"));
        EXPECT_TRUE(player.contains("max_hp"));
    }
}

TEST(TankBattlePluginTest, ShootReducesHealthOnImpact) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    std::uint32_t frame = 1;

    // 图1:将Alice移动到 (50,0),所以她在距离
    {
        auto input = make_input("battle_001", "alice", frame, R"({"action":"move","x":50,"y":0})");
        auto result = runtime.submit_input(input);
        EXPECT_TRUE(result.accepted);
        runtime.tick_instance("battle_001", frame, now_ms());
        frame++;
    }

    // 距离=50,速度=50 -> 到达1 点
    {
        auto input = make_input("battle_001", "alice", frame,
                                R"({"action":"shoot","target_user_id":"bob"})");
        auto result = runtime.submit_input(input);
        EXPECT_TRUE(result.accepted);
        runtime.tick_instance("battle_001", frame, now_ms());
        frame++;
    }

    // 快照3:投射器到达
    runtime.tick_instance("battle_001", frame, now_ms());

    // 检查 Bob的健康状况。
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    ASSERT_TRUE(parsed["players"].is_array());

    bool found_bob = false;
    for (const auto& player : parsed["players"]) {
        if (player["user_id"] == "bob") {
            EXPECT_EQ(player["hp"].get<int>(), 90); // 100 - 10 损害
            EXPECT_EQ(player["max_hp"].get<int>(), 100);
            found_bob = true;
            break;
        }
    }
    EXPECT_TRUE(found_bob);
}

TEST(TankBattlePluginTest, ShootWithAoeRadius) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob"), make_player("charlie")}, 33,
                            100, 30000);

    std::uint32_t frame = 1;

    // 图1:把 帧移开，使弹头有旅行时间。
    {
        auto input = make_input("battle_001", "alice", frame, R"({"action":"move","x":50,"y":0})");
        runtime.submit_input(input);
        runtime.tick_instance("battle_001", frame, now_ms());
        frame++;
    }

    // 框架2:甲壳虫用aoe_radius=10 拍 Bob
    // Bob和Charlie都在 (0,0) 中，所以它们都在 AoE 范围内。
    {
        auto input = make_input("battle_001", "alice", frame,
                                R"({"action":"shoot","target_user_id":"bob",)"
                                R"("aoe_radius":10})");
        runtime.submit_input(input);
        runtime.tick_instance("battle_001", frame, now_ms());
        frame++;
    }

    // 快照3:投射器到达
    runtime.tick_instance("battle_001", frame, now_ms());

    // 检查，Bob和Charlie都受到了 AOE 损伤。
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    ASSERT_TRUE(parsed["players"].is_array());

    for (const auto& player : parsed["players"]) {
        auto uid = player["user_id"].get<std::string>();
        if (uid == "alice") {
            EXPECT_EQ(player["hp"].get<int>(), 100);
        } else {
            // bob 和 charlie 在 (0,0) 中，都在 AoE 射线 (0,0) 内
            EXPECT_EQ(player["hp"].get<int>(), 90) << "user_id=" << uid;
        }
    }
}

TEST(TankBattlePluginTest, ShootWithDamageOverTime) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    std::uint32_t frame = 1;

    // 图1:Alice用 duration_frames =2 (对2 个 帧进行 DoT)
    // 在 (0,0) -> 即时射击到达
    {
        auto input = make_input("battle_001", "alice", frame,
                                R"({"action":"shoot","target_user_id":"bob",)"
                                R"("duration_frames":2})");
        auto result = runtime.submit_input(input);
        EXPECT_TRUE(result.accepted);
        runtime.tick_instance("battle_001", frame, now_ms());
        frame++;
    }

    // 框架2:DoT 标签1
    runtime.tick_instance("battle_001", frame, now_ms());
    frame++;

    // 框架3:DoT 点2 (最后一个点)
    runtime.tick_instance("battle_001", frame, now_ms());

    // Bob应该说：
    //   直接损害：10(框架1 撞击)
    //   排行第 1: 10 (二段)
    //   没有点 2: 10 (图3)
    // 总数：30 损害，HP =70
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    ASSERT_TRUE(parsed["players"].is_array());

    bool found_bob = false;
    for (const auto& player : parsed["players"]) {
        if (player["user_id"] == "bob") {
            EXPECT_EQ(player["hp"].get<int>(), 70);
            found_bob = true;
            break;
        }
    }
    EXPECT_TRUE(found_bob);
}

TEST(TankBattlePluginTest, ShootWithoutTargetReturnsAccepted) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    runtime.create_instance("battle_001", "room_001", "tank_battle",
                            {make_player("alice"), make_player("bob")}, 33, 100, 30000);

    // 射击没有 target_user_id -应接受，但无操作
    auto input = make_input("battle_001", "alice", 1, R"({"action":"shoot"})");
    auto result = runtime.submit_input(input);
    EXPECT_TRUE(result.accepted);

    // 帧推进
    runtime.tick_instance("battle_001", 1, now_ms());

    // 验证没有损害 (HP仍100)
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    ASSERT_FALSE(snap.payload.empty());

    auto parsed = json::parse(snap.payload);
    ASSERT_TRUE(parsed["players"].is_array());

    for (const auto& player : parsed["players"]) {
        EXPECT_EQ(player["hp"].get<int>(), 100);
    }
}
