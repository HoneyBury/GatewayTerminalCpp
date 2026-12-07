// 此头文件提供旧包含路径，坦克插件接口由可选的 demo 目标实现。
#pragma once

// NOTE (批次 A,2026-05-23):TankBattlePlugin实现转移到演示/游戏/
// tank_battle /服务器/ tank_plugin
// /.此标题为后退兼容性保留.该类
// 只有在使用BOOST_BUILD_TANK_DEMO = ON构建时可用。

#include "v2/battle/battle_ecs_components.h"
#include "v2/ecs/ecs_world.h"
#include "v2/realtime/instance_plugin.h"

#include <memory>
#include <string>
#include <unordered_map>

namespace v2::battle {

// ─── TankBattlePlugin ──────────────────────────────────────────────────
//
// 运行InstancePlugin用于坦克战斗游戏.管理
// 一个ECS世界 (MovementSystem, CombatSystem,
// BattleClockSystem) 和地图播放器 user_ids到实体。
//
// 输入格式 (JSON负载):
//   {"action":"move","x":10,"y":20}
//   {"action":"attack","target_user_id":"bob"}
//   {"action":"finish","reason":"surrender"}
//
// 快速拍摄负载 (JSON):
//   {"type":"tank.snapshot","players":[...],"frame":N}
//
// 结算有效负载 (JSON):
//   {"type":"tank.settlement","total_frames":N,"players":[...]}

class TankBattlePlugin final : public v2::realtime::InstancePlugin {
  public:
    ~TankBattlePlugin() override = default;

    // ── 生命周期回调 ──────────────────────────────────────────
    void on_instance_created(v2::realtime::InstanceContext& instance_ctx) override;
    void on_instance_destroyed(v2::realtime::InstanceContext& instance_ctx) noexcept override;
    void on_player_join(v2::realtime::InstanceContext& instance_ctx,
                        const v2::realtime::PlayerContext& player) override;
    void on_player_leave(v2::realtime::InstanceContext& instance_ctx,
                         const v2::realtime::PlayerContext& player) override;

    // ── 输入处理 ────────────────────────────────────────
    v2::realtime::InputResult on_input(v2::realtime::InstanceContext& instance_ctx,
                                       const v2::realtime::InputEnvelope& input) override;

    // ── 帧推进与仿真 ───────────────────────────────────────
    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext& instance_ctx,
                                    const v2::realtime::FrameContext& frame_ctx) noexcept override;

    // ── 快照与结算 ───────────────────────────────────
    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext& instance_ctx,
                                          bool is_resume = false) noexcept override;
    std::string
    build_settlement(v2::realtime::InstanceContext& instance_ctx,
                     const v2::realtime::SettlementContext& settlement_ctx) noexcept override;
    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext& instance_ctx,
                          const v2::realtime::PlayerContext& player) noexcept override;

  private:
    // 在此存储的内部插件状态.
    // instance_ctx.plugin_state也指出SPI合规性。
    struct State {
        std::unique_ptr<v2::ecs::SimpleWorld> world;
        std::unordered_map<std::string, v2::ecs::EntityHandle> player_entities;
        bool finish_requested = false;
    };

    [[nodiscard]] State& get_state(v2::realtime::InstanceContext& instance_ctx);
    [[nodiscard]] const State& get_state(const v2::realtime::InstanceContext& instance_ctx) const;

    void create_player_entity(State& state, const std::string& user_id);
};

} // namespace v2::battle
