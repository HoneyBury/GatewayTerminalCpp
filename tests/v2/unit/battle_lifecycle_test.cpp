// 覆盖对局的启动、空闲超时、玩家离线及结束后的资源行为。
// V2.5.0: BattleLifecycleSystem单位测试
//
// 生命周期状态过渡，
// 空时/离线时间和完成战斗的清理测试。

#include <gtest/gtest.h>

#include "v2/battle/battle_ecs_components.h"
#include "v2/battle/battle_simulation_world.h"

#include <memory>

namespace v2_battle_lifecycle_test {

using namespace v2::battle;
using v2::ecs::FrameContext;
using v2::ecs::SimpleWorld;

// ─── 自动过渡 ───────────────────────────────────────────────

TEST(V2BattleLifecycleTest, AutoTransitionFromCreatedToRunning) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>());

    const auto entity = world->create_entity();
    auto& meta = world->add_component<BattleMetadataComponent>(entity);
    meta.lifecycle = BattleLifecycleState::kCreated;

    world->tick(FrameContext{
        .battle_id = "b1",
        .room_id = "r1",
        .frame_number = 1,
    });

    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kRunning);
}

// ─── 在正常运行期间保持运行 ─────────────────────────

TEST(V2BattleLifecycleTest, StaysRunningDuringNormalOperation) {
    auto world = create_battle_world("b1", "r1", {"alice"}, 100);

    for (std::uint32_t f = 1; f <= 10; ++f) {
        ASSERT_TRUE(battle_world_process_input(*world, "alice", "move:1,1", 0, f).accepted);
        EXPECT_FALSE(battle_world_advance_frame(*world, f, "tick").should_finish);
    }

    EXPECT_EQ(battle_world_lifecycle(*world), BattleLifecycleState::kRunning);
}

// ─── 暂停时间 ──────────────────────────────────────────────────

TEST(V2BattleLifecycleTest, DetectsIdleTimeout) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>(5, 60));

    const auto entity = world->create_entity();
    auto& meta = world->add_component<BattleMetadataComponent>(entity);
    meta.lifecycle = BattleLifecycleState::kRunning;
    meta.next_input_seq = 1;

    // 标记5 次：idle_frames_ = 4 仍然 < 5
    for (std::uint32_t f = 1; f <= 5; ++f) {
        world->tick(FrameContext{.frame_number = f});
    }
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kRunning);

    // 第六点：idle_frames_ = 5 >= 5 -> kFinished
    world->tick(FrameContext{.frame_number = 6});
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kFinished);
}

// ─── 所有玩家在线休息 ──────────────────────────────────

TEST(V2BattleLifecycleTest, DetectsAllPlayersOffline) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>(300, 3));

    const auto meta_entity = world->create_entity();
    auto& meta = world->add_component<BattleMetadataComponent>(meta_entity);
    meta.lifecycle = BattleLifecycleState::kRunning;
    meta.next_input_seq = 1;

    const auto p1 = world->create_entity();
    auto& p1c = world->add_component<BattleParticipantComponent>(p1);
    p1c.online = false;

    const auto p2 = world->create_entity();
    auto& p2c = world->add_component<BattleParticipantComponent>(p2);
    p2c.online = false;

    // 标记2 次：离线_框架_ = 2 < 3
    for (std::uint32_t f = 1; f <= 2; ++f) {
        world->tick(FrameContext{.frame_number = f});
    }
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kRunning);

    // 第三点：线下_框架_ = 3 >= 3 -> kFinished
    world->tick(FrameContext{.frame_number = 3});
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kFinished);
}

// ─── 清洁完成 ──────────────────────────────────────────

TEST(V2BattleLifecycleTest, CleanupOnFinished) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>());

    const auto meta_entity = world->create_entity();
    auto& meta = world->add_component<BattleMetadataComponent>(meta_entity);
    meta.lifecycle = BattleLifecycleState::kFinished;

    const auto proj_entity = world->create_entity();
    auto& proj = world->add_component<ProjectileComponent>(proj_entity);
    proj.projectile_id = "proj_1";

    const auto dot_entity = world->create_entity();
    world->add_component<DamageOverlayComponent>(dot_entity);

    // 在启动之前验证组件存在
    EXPECT_NE(world->get_component<ProjectileComponent>(proj_entity), nullptr);
    EXPECT_NE(world->get_component<DamageOverlayComponent>(dot_entity), nullptr);

    // 标签 -> 清洁
    world->tick(FrameContext{});

    // 检查组件被删除
    EXPECT_EQ(world->get_component<ProjectileComponent>(proj_entity), nullptr);
    EXPECT_EQ(world->get_component<DamageOverlayComponent>(dot_entity), nullptr);
}

// ─── 没有空的世界 ────────────────────────────────────

TEST(V2BattleLifecycleTest, EmptyWorldNoCrash) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>());

    // 完全没有实体或组件
    world->tick(FrameContext{});
    // 不应该崩溃.
    SUCCEED();
}

// ─── 没有事故，当世界没有 BattleMetadataComponent ───────────

TEST(V2BattleLifecycleTest, NoMetadataNoCrash) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>());

    // 添加一个非元数据组件的实体
    const auto entity = world->create_entity();
    world->add_component<BattleParticipantComponent>(entity);

    world->tick(FrameContext{});
    SUCCEED();
}

// ─── 当输入到达时空置计设置 ───────────────────────

TEST(V2BattleLifecycleTest, IdleCounterResetsOnInput) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<BattleLifecycleSystem>(5, 60));

    const auto entity = world->create_entity();
    auto& meta = world->add_component<BattleMetadataComponent>(entity);
    meta.lifecycle = BattleLifecycleState::kRunning;
    meta.next_input_seq = 1;

    // 没有输入的3 次点击：idle_frames_变为2 (从初始 seq 0->1 开始，
    // 点击 1 有has_input = true,点击 2-3 积累)
    for (std::uint32_t f = 1; f <= 3; ++f) {
        world->tick(FrameContext{.frame_number = f});
    }
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kRunning);

    // 模拟到达的输入
    meta.next_input_seq = 2;

    // 标记：输入被检测到，idle_frames_重设为0
    world->tick(FrameContext{.frame_number = 4});
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kRunning);

    // 没有输入的其他4 次点击：idle_frames_ = 4 < 5
    for (std::uint32_t f = 5; f <= 8; ++f) {
        world->tick(FrameContext{.frame_number = f});
    }
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kRunning);

    // 另一个点击：idle_frames_ = 5 >= 5 -> kFinished
    world->tick(FrameContext{.frame_number = 9});
    EXPECT_EQ(meta.lifecycle, BattleLifecycleState::kFinished);
}

} // namespace v2_battle_lifecycle_test

// =========================================================================
// 使用InstanceRuntime的延长生命周期测试
//
// 测试跨实例同步性，生命周期边缘情况 (同时完成，
// 在完成时断开连接，结束后重新连接，
// 开始后玩家活动),以及500x500 的浸泡压力测试。
// =========================================================================

#include "v2/battle/tank_battle_plugin.h"
#include "v2/realtime/instance_runtime.h"
#include "v2/realtime/realtime_instance_types.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace {

// ─── 语音插件 (本地定义TU) ─────────────────────────
// 最小的插件回复输入并追踪点击数量。

class LifecycleEchoPlugin : public v2::realtime::InstancePlugin {
  public:
    void on_instance_created(v2::realtime::InstanceContext& ctx) override {
        ctx.plugin_state = this;
    }

    void on_player_join(v2::realtime::InstanceContext&,
                        const v2::realtime::PlayerContext&) override {}

    void on_player_leave(v2::realtime::InstanceContext&,
                         const v2::realtime::PlayerContext&) override {}

    v2::realtime::InputResult on_input(v2::realtime::InstanceContext&,
                                       const v2::realtime::InputEnvelope& input) override {
        last_input_ = input.payload;
        return v2::realtime::InputResult{
            .accepted = true,
            .ack_seq = static_cast<std::uint64_t>(++ack_counter_),
        };
    }

    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext&,
                                    const v2::realtime::FrameContext& frame_ctx) noexcept override {
        tick_count_++;
        return v2::realtime::TickStats{
            .frame_number = frame_ctx.frame_number,
            .inputs_processed = static_cast<std::uint32_t>(frame_ctx.inputs_this_tick.size()),
            .tick_duration_ms = 0.1,
        };
    }

    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext&,
                                          bool is_resume) noexcept override {
        v2::realtime::Snapshot snap;
        snap.payload_type = "echo.snapshot";
        snap.payload = "tick:" + std::to_string(tick_count_);
        snap.is_resume = is_resume;
        return snap;
    }

    std::string build_settlement(v2::realtime::InstanceContext&,
                                 const v2::realtime::SettlementContext& sctx) noexcept override {
        return R"({"status":"ok","total_frames":)" + std::to_string(sctx.total_frames) + "}";
    }

    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext&,
                          const v2::realtime::PlayerContext& player) noexcept override {
        v2::realtime::Snapshot snap;
        snap.payload_type = "echo.resume";
        snap.payload = "resume:" + player.user_id;
        snap.frame_number = static_cast<std::uint32_t>(tick_count_);
        snap.is_resume = true;
        return snap;
    }

    int tick_count_ = 0;
    std::string last_input_;
    int ack_counter_ = 0;
};

std::unique_ptr<v2::realtime::InstancePlugin> create_echo_plugin() {
    return std::make_unique<LifecycleEchoPlugin>();
}

// ─── 假插件：浸泡测试的总费用绝对最小 ─────────

class FakePlugin : public v2::realtime::InstancePlugin {
  public:
    void on_instance_created(v2::realtime::InstanceContext& ctx) override {
        ctx.plugin_state = this;
    }

    void on_player_join(v2::realtime::InstanceContext&,
                        const v2::realtime::PlayerContext&) override {}

    void on_player_leave(v2::realtime::InstanceContext&,
                         const v2::realtime::PlayerContext&) override {}

    v2::realtime::InputResult on_input(v2::realtime::InstanceContext&,
                                       const v2::realtime::InputEnvelope&) override {
        return v2::realtime::InputResult{.accepted = true};
    }

    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext&,
                                    const v2::realtime::FrameContext&) noexcept override {
        return v2::realtime::TickStats{};
    }

    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext&, bool) noexcept override {
        return v2::realtime::Snapshot{};
    }

    std::string build_settlement(v2::realtime::InstanceContext&,
                                 const v2::realtime::SettlementContext&) noexcept override {
        return R"({"status":"ok"})";
    }

    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext&,
                          const v2::realtime::PlayerContext&) noexcept override {
        return v2::realtime::Snapshot{};
    }
};

std::unique_ptr<v2::realtime::InstancePlugin> create_fake_plugin() {
    return std::make_unique<FakePlugin>();
}

// ─── 坦克战斗工厂 (本地) ───────────────────────────────────────

std::unique_ptr<v2::realtime::InstancePlugin> create_tank_battle_plugin() {
    return std::make_unique<v2::battle::TankBattlePlugin>();
}

// ─── 助手 ───────────────────────────────────────────────────────────

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

v2::realtime::InputEnvelope make_tank_input(const std::string& instance_id,
                                            const std::string& user_id, std::uint64_t seq,
                                            const std::string& payload) {
    v2::realtime::InputEnvelope input;
    input.instance_id = instance_id;
    input.user_id = user_id;
    input.seq = seq;
    input.payload_type = "tank.input";
    input.payload = payload;
    return input;
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════
// 1.跨实例同步性
// ═══════════════════════════════════════════════════════════════════════

TEST(BattleLifecycleExtendedTest, CrossInstanceConcurrency) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("echo", &create_echo_plugin);
    runtime.register_plugin("fake", &create_fake_plugin);

    v2::realtime::PlayerContext p;
    p.user_id = "alice";

    // 创建三个实例 — 两个回声，一个假 (不同的插件类型).
    // 每个 `create_instance` 调用给工厂，
    // 生成一个独立的插件实例，
    ASSERT_FALSE(runtime.create_instance("a", "room_1", "echo", {p}).empty());
    ASSERT_FALSE(runtime.create_instance("b", "room_2", "echo", {p}).empty());
    ASSERT_FALSE(runtime.create_instance("c", "room_3", "fake", {p}).empty());
    ASSERT_EQ(runtime.instance_count(), 3);

    // ── 第一个阶段：点击25 次，检查独立的框架前进 ──
    auto ts = now_ms();
    for (std::uint32_t f = 1; f <= 25; ++f) {
        auto results = runtime.tick_all(ts);
        ASSERT_EQ(results.size(), 3);
    }

    auto snaps = runtime.list_instances();
    for (const auto& s : snaps) {
        EXPECT_EQ(s.frame_number, 25)
            << "instance " << s.instance_id << " should have frame 25 after 25 ticks";
    }

    // ── 第二阶段：一个实例的输入必须 NOT 泄漏到其他实例中 ──
    v2::realtime::InputEnvelope in;
    in.instance_id = "a";
    in.user_id = "alice";
    in.seq = 1;
    in.payload_type = "echo.input";
    in.payload = R"({"action":"hello"})";
    ASSERT_TRUE(runtime.submit_input(in).accepted);

    snaps = runtime.list_instances();
    for (const auto& s : snaps) {
        if (s.instance_id == "a") {
            EXPECT_EQ(s.input_queue_size, 1);
        } else {
            EXPECT_EQ(s.input_queue_size, 0)
                << "instance " << s.instance_id << " should have empty input queue";
        }
    }

    // ── 阶段 3：仅实例 'a' 收到输入，但所有实例都推进一帧 ────
    runtime.tick_all(ts);
    snaps = runtime.list_instances();
    for (const auto& s : snaps) {
        EXPECT_EQ(s.frame_number, 26) << s.instance_id;
    }

    // ── 第四阶段：摧毁一个，验证其他人不受影响 ──
    runtime.destroy_instance("b");
    EXPECT_EQ(runtime.instance_count(), 2);
    EXPECT_EQ(runtime.get_instance_state("a"), v2::realtime::InstanceState::kRunning);
    EXPECT_EQ(runtime.get_instance_state("c"), v2::realtime::InstanceState::kRunning);
    EXPECT_EQ(runtime.get_instance_state("b"), v2::realtime::InstanceState::kClosed);

    // 剩下的情况仍然正常
    runtime.tick_all(ts);
    EXPECT_TRUE(runtime.contains_instance("a"));
    EXPECT_TRUE(runtime.contains_instance("c"));
}

// ═══════════════════════════════════════════════════════════════════════
// 2. 生命周期边缘盒子
// ═══════════════════════════════════════════════════════════════════════

// ─── 2a. 同时完成 ─────────────────────────────────────────────
//
// 两个玩家都在同一个框架上提交结局.运
// 行时间必须耗尽两种输入并处理它们，
// 结算事件。

TEST(BattleLifecycleExtendedTest, ConcurrentFinish) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    // 捕获结算事件以验证确切的发射
    int finish_event_count = 0;
    (void)runtime.set_event_callback([&](const v2::realtime::InstanceEvent& event) {
        if (event.type == v2::realtime::InstanceEvent::Type::kInstanceFinished) {
            ++finish_event_count;
        }
    });

    v2::realtime::PlayerContext p1, p2;
    p1.user_id = "alice";
    p2.user_id = "bob";

    runtime.create_instance("battle_001", "room_001", "tank_battle", {p1, p2}, 33, 100, 30000);

    // 两名玩家都在同一场比赛中完成。
    auto in1 =
        make_tank_input("battle_001", "alice", 1, R"({"action":"finish","reason":"surrender"})");
    auto in2 =
        make_tank_input("battle_001", "bob", 1, R"({"action":"finish","reason":"surrender"})");
    EXPECT_TRUE(runtime.submit_input(in1).accepted);
    EXPECT_TRUE(runtime.submit_input(in2).accepted);

    // 单点排空，输入和触发器都完成
    auto stats = runtime.tick_instance("battle_001", 1, now_ms());
    EXPECT_TRUE(stats.should_finish);
    EXPECT_EQ(runtime.get_instance_state("battle_001"), v2::realtime::InstanceState::kFinished);

    // 一个终点事件应该发射。
    EXPECT_EQ(finish_event_count, 1);
}

// ─── 2b. 完成过程中断电 ──────────────────────────────────────
//
// 一个玩家提交一个终点操作. 在 帧推进处理它之前，
// 后端检测到另一个玩家的断开连接并外部调用finish_instance
// ().这测试了插件驱动的终
// 点和外部触发器终点之间的竞赛。

TEST(BattleLifecycleExtendedTest, DisconnectDuringFinish) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    int finish_event_count = 0;
    (void)runtime.set_event_callback([&](const v2::realtime::InstanceEvent& event) {
        if (event.type == v2::realtime::InstanceEvent::Type::kInstanceFinished) {
            ++finish_event_count;
        }
    });

    v2::realtime::PlayerContext p1, p2;
    p1.user_id = "alice";
    p2.user_id = "bob";

    runtime.create_instance("battle_001", "room_001", "tank_battle", {p1, p2}, 33, 100, 30000);

    // 启动实例
    runtime.tick_instance("battle_001", 1, now_ms());

    // Alice提出了结局
    auto input =
        make_tank_input("battle_001", "alice", 2, R"({"action":"finish","reason":"surrender"})");
    EXPECT_TRUE(runtime.submit_input(input).accepted);

    // 波布 "disconnects" — 后端调用finish_instance外部，而
    // 终端输入仍然在排列中
    runtime.finish_instance("battle_001", v2::realtime::FinishReason::kPlayerDisconnected);

    // 标签 — 运行时已经完成实例，所以这个标签
    // 应该看到完整状态，并早点返回。
    runtime.tick_instance("battle_001", 2, now_ms());

    // 阶段必须通过两条完成路径之一完成
    EXPECT_EQ(runtime.get_instance_state("battle_001"), v2::realtime::InstanceState::kFinished);

    // 必须发出一个终点事件
    // (第二次终端电话已经完成了，因此无运行).
    EXPECT_EQ(finish_event_count, 1);
}

// ─── 2c. 完成后重新连接 ────────────────────────────────────────
//
// 在 finish_instance () 之后，实例仍然存在于内存中
// .重新连接尝试应该返回最后的游戏状态快照.在
// destroy_instance () 后，相同的尝试返回空白。

TEST(BattleLifecycleExtendedTest, ReconnectAfterFinish) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    v2::realtime::PlayerContext p1, p2;
    p1.user_id = "alice";
    p2.user_id = "bob";

    runtime.create_instance("battle_001", "room_001", "tank_battle", {p1, p2}, 33, 100, 30000);

    // 点击启动实例
    runtime.tick_instance("battle_001", 1, now_ms());

    // 完成正常
    runtime.finish_instance("battle_001");
    EXPECT_EQ(runtime.get_instance_state("battle_001"), v2::realtime::InstanceState::kFinished);

    // 在完成时重新连接 (仍在内存中的实例) 将返回
    // 最后的游戏状态 — 插件状态在完成时不会被摧毁。
    auto snap = runtime.get_resume_snapshot("battle_001", "alice");
    EXPECT_FALSE(snap.payload.empty()) << "resume snapshot should contain final state after finish";
    EXPECT_TRUE(snap.is_resume);
    EXPECT_EQ(snap.payload_type, "tank.snapshot");

    // 不存在的玩家仍然返回空
    auto no_such_player = runtime.get_resume_snapshot("battle_001", "nobody");
    EXPECT_TRUE(no_such_player.payload.empty());

    // 破坏后，重新连接返回空
    runtime.destroy_instance("battle_001");
    auto after_destroy = runtime.get_resume_snapshot("battle_001", "alice");
    EXPECT_TRUE(after_destroy.payload.empty());
}

// ─── 2d. 开始后的玩家活动 ───────────────────────────────────
//
// 验证一个已知玩家在实例启动后可以进行交互，
// 并且从未知的玩家 (不在最初的玩家列表中)
// 可正常处理输入。

TEST(BattleLifecycleExtendedTest, PlayerActivityAfterStart) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("tank_battle", &create_tank_battle_plugin);

    v2::realtime::PlayerContext p1;
    p1.user_id = "alice";

    runtime.create_instance("battle_001", "room_001", "tank_battle", {p1}, 33, 100, 30000);

    // 从 kWaitingPlayers到 kRunning的第一个 帧推进过渡
    auto ts = now_ms();
    runtime.tick_instance("battle_001", 1, ts);
    EXPECT_EQ(runtime.get_instance_state("battle_001"), v2::realtime::InstanceState::kRunning);

    // 在实例运行后，Alice (已知玩家) 提交输入
    auto input = make_tank_input("battle_001", "alice", 1, R"({"action":"move","x":25,"y":25})");
    EXPECT_TRUE(runtime.submit_input(input).accepted);

    // 帧推进处理Alice的输入
    auto stats = runtime.tick_instance("battle_001", 2, ts);
    EXPECT_EQ(stats.inputs_processed, 1);
    EXPECT_EQ(stats.frame_number, 2);

    // 不存在的玩家输入在队列级别上被接受，
    // 但插件在 on_input期间拒绝 (播放器未找到)
    auto bad = make_tank_input("battle_001", "stranger", 1, R"({"action":"move","x":99,"y":99})");
    EXPECT_TRUE(runtime.submit_input(bad).accepted)
        << "runtime accepts at queue level even for unknown player";

    stats = runtime.tick_instance("battle_001", 3, ts);
    // 不知名玩家的输入被删除，但插件拒绝了，
    // 因为"stranger"不是已知的播放器实体。
    // 因此inputs_processed应为此 帧推进。
    EXPECT_EQ(stats.inputs_processed, 0);

    // 实例继续正常运行
    EXPECT_EQ(runtime.get_instance_state("battle_001"), v2::realtime::InstanceState::kRunning);
}

// ═══════════════════════════════════════════════════════════════════════
// 3. 500 个实例 x 500 个 帧 水测试
// ═══════════════════════════════════════════════════════════════════════
//
// 压力测试：创建500 个实例以最小的
// FakePlugin,然后运行500 个tick_all周期.验证没有崩
// 都能执行完全部帧。
//
// 默认禁用.使用：
//   ctest --output-on-failure -C Debug -R "battle_lifecycle_test" --
//   --gtest_also_run_disabled_tests

TEST(BattleLifecycleExtendedTest, DISABLED_Soak500x500) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("fake", &create_fake_plugin);

    // ── 创建500 个实例 ──────────────────────────────────────
    for (int i = 0; i < 500; ++i) {
        v2::realtime::PlayerContext player;
        player.user_id = "player_" + std::to_string(i);

        auto id =
            runtime.create_instance("inst_" + std::to_string(i), "soak_room", "fake", {player},
                                    33,     // tick_interval_ms
                                    0,      // max_frames (无限)
                                    30000); // resume_window_ms
        ASSERT_FALSE(id.empty()) << "failed at instance " << i;
    }
    ASSERT_EQ(runtime.instance_count(), 500);

    // ── 为所有实例推进 500 帧 ───────────────────────────────────
    auto start = now_ms();
    for (std::uint32_t f = 1; f <= 500; ++f) {
        auto results = runtime.tick_all(start);
        ASSERT_EQ(results.size(), 500)
            << "tick_all returned " << results.size() << " stats at cycle " << f;
    }
    auto elapsed = now_ms() - start;

    // ── 检查没有碰撞，所有实例都在正确的框架 ──
    ASSERT_EQ(runtime.instance_count(), 500);

    auto snapshots = runtime.list_instances();
    ASSERT_EQ(snapshots.size(), 500);
    for (const auto& snap : snapshots) {
        EXPECT_EQ(snap.frame_number, 500)
            << "instance " << snap.instance_id << " should have frame 500 after 500 ticks";
        EXPECT_EQ(snap.state, v2::realtime::InstanceState::kRunning) << snap.instance_id;
    }

    (void)elapsed; // 在测试输出中可见过的时间
}
