// 时钟、参与者状态与对局元数据分开保存，便于各系统声明访问依赖。
#pragma once

#include "v2/battle/battle_actor_messages.h"
#include "v2/ecs/component.h"
#include "v2/ecs/system.h"

#include <cstdint>
#include <string>
#include <vector>

namespace v2::battle {

struct BattleClockComponent final : v2::ecs::Component {
    std::uint32_t frame_number = 0;
    std::string last_trigger;
};

struct BattleParticipantComponent final : v2::ecs::Component {
    std::string user_id;
    bool online = true;
    std::int64_t score = 0;
    std::uint32_t last_submitted_frame = 0;
    std::uint32_t last_acked_frame = 0;
    std::string pending_input_data;
    std::string pending_target_user_id;
    std::int32_t pending_move_x = 0;
    std::int32_t pending_move_y = 0;
    bool has_pending_move = false;
    std::int32_t facing_dx = 1;
    std::int32_t facing_dy = 0;
    bool has_pending_fire = false;
    std::int32_t pending_fire_dx = 1;
    std::int32_t pending_fire_dy = 0;
};

struct BattleMetadataComponent final : v2::ecs::Component {
    std::string battle_id;
    std::string room_id;
    BattleLifecycleState lifecycle = BattleLifecycleState::kCreated;
    std::uint64_t next_input_seq = 1;
    std::uint32_t max_frames = 0;
    std::uint32_t current_frame_number = 0;
};

struct BattleReplayFrameRecord {
    std::uint32_t frame_number = 0;

    struct ParticipantState {
        std::string user_id;
        std::int32_t x = 0;
        std::int32_t y = 0;
        std::int32_t hp = 0;
        std::int64_t score = 0;
        bool online = true;
    };

    std::vector<ParticipantState> participants;
    BattleLifecycleState lifecycle = BattleLifecycleState::kCreated;
};

struct BattleReplayLogComponent final : v2::ecs::Component {
    std::vector<BattleReplayInputRecord> replay_inputs;
    std::vector<BattleReplayFrameRecord> frame_snapshots;
};

struct PositionComponent final : v2::ecs::Component {
    std::int32_t x = 0;
    std::int32_t y = 0;
};

struct HealthComponent final : v2::ecs::Component {
    std::int32_t hp = 100;
    std::int32_t max_hp = 100;
};

struct AttackStateComponent final : v2::ecs::Component {
    std::int32_t damage = 10;
    std::int32_t range = 1;
    std::string last_target_user_id;
};

// 2.3.0:反作弊攻击冷却追踪
struct AttackCooldownComponent final : v2::ecs::Component {
    std::uint32_t last_attack_frame = 0;
    std::uint32_t cooldown_frames = 3; // 攻击间的矿山框架
    std::uint32_t attacks_this_frame = 0;
    static constexpr std::uint32_t kMaxAttacksPerFrame = 1;
};

class BattleClockSystem final : public v2::ecs::System {
  public:
    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;
};

class BattleInputSystem final : public v2::ecs::System {
  public:
    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;
};

class BattleLifecycleSystem final : public v2::ecs::System {
  public:
    explicit BattleLifecycleSystem(std::uint32_t max_idle_frames = 300,
                                   std::uint32_t max_offline_frames = 60);

    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;

  private:
    std::uint32_t max_idle_frames_;
    std::uint32_t max_offline_frames_;
    std::uint32_t idle_frames_ = 0;
    std::uint32_t offline_frames_ = 0;
    std::uint64_t last_input_seq_ = 0;
};

class BattleReplaySystem final : public v2::ecs::System {
  public:
    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;
};

// 3.4.0:具有旅行时间的抛射物
struct ProjectileComponent final : v2::ecs::Component {
    std::string projectile_id;  // 唯一 ID
    std::string owner_user_id;  // 谁开枪了?
    std::string target_user_id; // 预期的目标 (Aoe 为空)
    std::int32_t start_x = 0;   // 发射位置
    std::int32_t start_y = 0;
    std::int32_t target_x = 0; // 目标位置
    std::int32_t target_y = 0;
    std::int32_t dir_x = 1;
    std::int32_t dir_y = 0;
    std::int32_t damage = 10;          // 冲击损害
    std::int32_t speed = 50;           // 每个框架的曼哈顿距离
    std::int32_t aoe_radius = 0;       // 0 = 单个目标，>0 = AoE
    std::uint32_t duration_frames = 0; // 超过时间损坏的框架 (0 = 即时)
    std::uint32_t current_frame = 0;   // 经过的框架
    bool active = true;
};

// 3.4.0:对实体的损害过期效应
struct DamageOverlayComponent final : v2::ecs::Component {
    std::string source_projectile_id;
    std::int32_t damage_per_tick = 0;
    std::uint32_t remaining_ticks = 0;
    std::uint32_t interval_frames = 1; // 应用每一个 N 框架
    std::uint32_t last_applied_frame = 0;
};

} // namespace v2::battle
