// 用可控插件触发生命周期、错误和异常，检查运行时隔离及回调契约。
// SPI 合规性测试
//
// 验证InstancePlugin
// SPI合同被InstanceRuntime维持：
//   - MinimalPlugin生命周期工作 (创建，点击，快照，结算)
//   - 运行时隔离插件异常，继续运行。
//   - build_snapshot / build_settlement产生的预期产量
//
// 这些测试验证实了框架层面的担保，而不是商业逻辑。

#include <gtest/gtest.h>

#include "v2/realtime/instance_plugin.h"
#include "v2/realtime/instance_runtime.h"
#include "v2/realtime/realtime_instance_types.h"

#include <atomic>
#include <chrono>
#include <string>
#include <vector>

namespace {

// ─── MinimalPlugin:最简单的InstancePlugin ─────────────────
//
// 追踪生命周期电话，存储一个简单的点击计数器，
// 并返回确定性快照/结算负载。

class MinimalPlugin : public v2::realtime::InstancePlugin {
  public:
    void on_instance_created(v2::realtime::InstanceContext& ctx) override {
        created_called_ = true;
        created_instance_id_ = ctx.instance_id;
        // 存储一个指针到自己，所以运行时可以追踪我们
        ctx.plugin_state = this;
    }

    void on_player_join(v2::realtime::InstanceContext& /*实例上下文*/,
                        const v2::realtime::PlayerContext& /*玩家*/) override {
        player_join_count_++;
    }

    void on_player_leave(v2::realtime::InstanceContext& /*实例上下文*/,
                         const v2::realtime::PlayerContext& /*玩家*/) override {
        player_leave_count_++;
    }

    v2::realtime::InputResult on_input(v2::realtime::InstanceContext& /*实例上下文*/,
                                       const v2::realtime::InputEnvelope& input) override {
        last_input_payload_ = input.payload;
        return v2::realtime::InputResult{
            .accepted = true, .ack_seq = static_cast<std::uint64_t>(++input_ack_counter_)};
    }

    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext& /*实例上下文*/,
                                    const v2::realtime::FrameContext& frame_ctx) noexcept override {
        tick_count_++;
        last_tick_frame_ = frame_ctx.frame_number;
        inputs_in_last_tick_ = static_cast<int>(frame_ctx.inputs_this_tick.size());

        v2::realtime::TickStats stats;
        stats.frame_number = frame_ctx.frame_number;
        stats.inputs_processed = static_cast<std::uint32_t>(frame_ctx.inputs_this_tick.size());
        stats.tick_duration_ms = 0.5;
        return stats;
    }

    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext& /*实例上下文*/,
                                          bool is_resume) noexcept override {
        snapshot_call_count_++;
        v2::realtime::Snapshot snap;
        snap.payload_type = "minimal.snapshot";
        snap.payload = "frame:" + std::to_string(tick_count_);
        snap.is_full = true;
        snap.is_resume = is_resume;
        return snap;
    }

    std::string build_settlement(v2::realtime::InstanceContext& /*实例上下文*/,
                                 const v2::realtime::SettlementContext& sctx) noexcept override {
        settlement_call_count_++;
        return std::string(R"({"status":"ok","total_frames":)") +
               std::to_string(sctx.total_frames) + "}";
    }

    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext& /*实例上下文*/,
                          const v2::realtime::PlayerContext& player) noexcept override {
        resume_snapshot_call_count_++;
        v2::realtime::Snapshot snap;
        snap.payload_type = "minimal.resume";
        snap.payload = "resume:" + player.user_id;
        snap.frame_number = tick_count_;
        snap.is_resume = true;
        return snap;
    }

    // 对测试断言的可观察性
    bool created_called_ = false;
    std::string created_instance_id_;
    int player_join_count_ = 0;
    int player_leave_count_ = 0;
    std::string last_input_payload_;
    int input_ack_counter_ = 0;
    int tick_count_ = 0;
    int last_tick_frame_ = 0;
    int inputs_in_last_tick_ = 0;
    int snapshot_call_count_ = 0;
    int settlement_call_count_ = 0;
    int resume_snapshot_call_count_ = 0;
};

// 工厂功能
std::unique_ptr<v2::realtime::InstancePlugin> create_minimal_plugin() {
    return std::make_unique<MinimalPlugin>();
}

// ─── ThrowOnInputPlugin:只投入on_input ─────────────────────
//
// 用于验证 on_input 中的例外是否被捕获和记录，
// 运行时间正常持续。

class ThrowOnInputPlugin : public v2::realtime::InstancePlugin {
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
        throw_count_++;
        throw std::runtime_error("simulated input failure");
    }

    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext&,
                                    const v2::realtime::FrameContext& frame_ctx) noexcept override {
        tick_count_++;
        v2::realtime::TickStats stats;
        stats.frame_number = frame_ctx.frame_number;
        stats.inputs_processed = static_cast<std::uint32_t>(frame_ctx.inputs_this_tick.size());
        return stats;
    }

    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext&, bool) noexcept override {
        v2::realtime::Snapshot snap;
        snap.payload_type = "throw_on_input.snapshot";
        return snap;
    }

    std::string build_settlement(v2::realtime::InstanceContext&,
                                 const v2::realtime::SettlementContext&) noexcept override {
        return R"({"status":"ok"})";
    }

    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext&,
                          const v2::realtime::PlayerContext&) noexcept override {
        v2::realtime::Snapshot snap;
        snap.payload_type = "throw_on_input.resume";
        snap.is_resume = true;
        return snap;
    }

    int throw_count_ = 0;
    int tick_count_ = 0;
};

std::unique_ptr<v2::realtime::InstancePlugin> create_throw_on_input_plugin() {
    return std::make_unique<ThrowOnInputPlugin>();
}

// ─── ThrowOnInstanceCreatedPlugin:抛入on_instance_created ─────
//
// 用于验证在创建过程中丢弃的
// 插件不会将实例插入运行时间。

class ThrowOnInstanceCreatedPlugin : public v2::realtime::InstancePlugin {
  public:
    void on_instance_created(v2::realtime::InstanceContext& /*实例上下文*/) override {
        throw std::runtime_error("creation failed");
    }

    void on_player_join(v2::realtime::InstanceContext&,
                        const v2::realtime::PlayerContext&) override {}
    void on_player_leave(v2::realtime::InstanceContext&,
                         const v2::realtime::PlayerContext&) override {}

    v2::realtime::InputResult on_input(v2::realtime::InstanceContext&,
                                       const v2::realtime::InputEnvelope&) override {
        return {.accepted = true};
    }

    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext&,
                                    const v2::realtime::FrameContext&) noexcept override {
        return {};
    }

    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext&, bool) noexcept override {
        return {};
    }

    std::string build_settlement(v2::realtime::InstanceContext&,
                                 const v2::realtime::SettlementContext&) noexcept override {
        return {};
    }

    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext&,
                          const v2::realtime::PlayerContext&) noexcept override {
        return {};
    }
};

std::unique_ptr<v2::realtime::InstancePlugin> create_throw_on_create_plugin() {
    return std::make_unique<ThrowOnInstanceCreatedPlugin>();
}

} // namespace

// ─── 测试 ──────────────────────────────────────────────────────────

// M4 - SPI -01:MinimalPlugin生命周期 — 创建，点击，快照，结算
TEST(SpiComplianceTest, MinimalPluginLifecycle) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("minimal", &create_minimal_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";
    player.display_name = "Alice";

    auto id = runtime.create_instance("test_001", "room_001", "minimal", {player});
    EXPECT_EQ(id, "test_001");
    EXPECT_EQ(runtime.instance_count(), 1);
    EXPECT_EQ(runtime.get_instance_state("test_001"), v2::realtime::InstanceState::kWaitingPlayers);

    // 标记转向运行
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();
    auto stats = runtime.tick_instance("test_001", 1, now);
    EXPECT_EQ(stats.frame_number, 1);
    EXPECT_EQ(runtime.get_instance_state("test_001"), v2::realtime::InstanceState::kRunning);

    // 完成和验证结算
    runtime.finish_instance("test_001");
    EXPECT_EQ(runtime.get_instance_state("test_001"), v2::realtime::InstanceState::kFinished);
}

// M4 - SPI -02:插件放入 on_instance_created不会创建实例
TEST(SpiComplianceTest, PluginThrowOnCreateDoesNotCreateInstance) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("throw_create", &create_throw_on_create_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    auto id = runtime.create_instance("test_001", "room_001", "throw_create", {player});
    EXPECT_TRUE(id.empty());
    EXPECT_EQ(runtime.instance_count(), 0);
}

// M4 - SPI -03:插件投放在 on_input是孤立的 — 运行时继续
TEST(SpiComplianceTest, PluginThrowOnInputIsIsolated) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("throw_input", &create_throw_on_input_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    auto id = runtime.create_instance("test_001", "room_001", "throw_input", {player});
    EXPECT_EQ(id, "test_001");

    // 提交输入 — 这些将投放在插件的 on_input
    v2::realtime::InputEnvelope input;
    input.instance_id = "test_001";
    input.user_id = "alice";
    input.seq = 1;
    input.payload = R"({"action":"move"})";

    auto submit_result = runtime.submit_input(input);
    EXPECT_TRUE(submit_result.accepted);

    // 标记 — on_input例外被捕获.运行时仍然应该产生标记。
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();
    auto stats = runtime.tick_instance("test_001", 1, now);
    EXPECT_EQ(stats.frame_number, 1);
    // 在 on_input 中的例外是指输入被 NOT 接受到框架中
    EXPECT_EQ(stats.inputs_processed, 0);
}

// M4 - SPI -03b:多个抛物输入单独隔离
TEST(SpiComplianceTest, MultipleThrowingInputsIsolated) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("throw_input", &create_throw_on_input_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    auto id = runtime.create_instance("test_001", "room_001", "throw_input", {player});
    EXPECT_EQ(id, "test_001");

    // 提交多个输入
    for (int i = 0; i < 5; i++) {
        v2::realtime::InputEnvelope input;
        input.instance_id = "test_001";
        input.user_id = "alice";
        input.seq = i + 1;
        auto result = runtime.submit_input(input);
        EXPECT_TRUE(result.accepted);
    }

    // — 所有应该被抛弃 on_input
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();
    auto stats = runtime.tick_instance("test_001", 1, now);
    EXPECT_EQ(stats.frame_number, 1);
    EXPECT_EQ(stats.inputs_processed, 0);
}

// M4 - SPI -04:build_snapshot正常路径产生预期输出
TEST(SpiComplianceTest, BuildSnapshotNormalPath) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("minimal", &create_minimal_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    runtime.create_instance("test_001", "room_001", "minimal", {player});

    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();

    // 标记生成快照
    auto stats = runtime.tick_instance("test_001", 1, now);
    EXPECT_GE(stats.frame_number, 1);

    // 验证重连快照工作
    auto resume = runtime.get_resume_snapshot("test_001", "alice");
    EXPECT_TRUE(resume.is_resume);
    EXPECT_EQ(resume.payload_type, "minimal.resume");
    EXPECT_EQ(resume.payload, "resume:alice");
}

// M4 - SPI -05: build_settlement正常路径
TEST(SpiComplianceTest, BuildSettlementNormalPath) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("minimal", &create_minimal_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    runtime.create_instance("test_001", "room_001", "minimal", {player});

    // 帧推进一些框架。
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();
    runtime.tick_instance("test_001", 1, now);
    runtime.tick_instance("test_001", 2, now + 33);

    // 完成和验证结算是没有错误的
    runtime.finish_instance("test_001");
    EXPECT_EQ(runtime.get_instance_state("test_001"), v2::realtime::InstanceState::kFinished);
}

// M4 - SPI -06:在未知的插件类型上运行时不会崩溃
TEST(SpiComplianceTest, UnknownPluginTypeReturnsEmpty) {
    v2::realtime::InstanceRuntime runtime;

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    auto id = runtime.create_instance("test_001", "room_001", "nonexistent", {player});
    EXPECT_TRUE(id.empty());
    EXPECT_EQ(runtime.instance_count(), 0);
}

// M4 - SPI -07: MinimalPlugin完整生命周期 — 输入，点击3 个框架，完成
TEST(SpiComplianceTest, MinimalFullLifecycle) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("minimal", &create_minimal_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    runtime.create_instance("test_001", "room_001", "minimal", {player});

    // 提交输入并点击多个框架
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();

    for (int frame = 1; frame <= 3; frame++) {
        v2::realtime::InputEnvelope input;
        input.instance_id = "test_001";
        input.user_id = "alice";
        input.seq = frame;
        input.payload = "input_" + std::to_string(frame);
        auto submit = runtime.submit_input(input);
        EXPECT_TRUE(submit.accepted);

        auto stats = runtime.tick_instance("test_001", frame, now + (frame - 1) * 33);
        EXPECT_EQ(stats.frame_number, frame);
    }

    EXPECT_EQ(runtime.instance_count(), 1);

    runtime.finish_instance("test_001");
    EXPECT_EQ(runtime.get_instance_state("test_001"), v2::realtime::InstanceState::kFinished);

    // 摧毁
    runtime.destroy_instance("test_001");
    EXPECT_EQ(runtime.instance_count(), 0);
}

// M4 - SPI -08:为不存在的玩家/用户恢复快照
TEST(SpiComplianceTest, ResumeSnapshotForNonexistentPlayer) {
    v2::realtime::InstanceRuntime runtime;
    runtime.register_plugin("minimal", &create_minimal_plugin);

    v2::realtime::PlayerContext player;
    player.user_id = "alice";

    runtime.create_instance("test_001", "room_001", "minimal", {player});

    auto snap = runtime.get_resume_snapshot("test_001", "nonexistent");
    EXPECT_TRUE(snap.payload.empty());
}

// M4 - SPI -09:恢复不存在实例的快照返回空
TEST(SpiComplianceTest, ResumeSnapshotForNonexistentInstance) {
    v2::realtime::InstanceRuntime runtime;

    auto snap = runtime.get_resume_snapshot("no_such_inst", "alice");
    EXPECT_TRUE(snap.payload.empty());
}
