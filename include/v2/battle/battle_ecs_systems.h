// 移动、战斗和弹体系统在世界中更新权威状态，客户端只提交操作意图。
#pragma once

#include "v2/ecs/entity.h"
#include "v2/ecs/system.h"

#include <cstdint>
#include <string>

namespace v2::battle {

struct ProjectileComponent; // 转账声明

class MovementSystem final : public v2::ecs::System {
  public:
    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;
};

class CombatSystem final : public v2::ecs::System {
  public:
    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;
};

// 3.4.0:投射器/AoE 系统，航行时间和超时损坏
class ProjectileSystem final : public v2::ecs::System {
  public:
    void run(v2::ecs::World& world, const v2::ecs::FrameContext& ctx) override;

    // 助手：生成一个抛射物，并将其添加到世界
    // 返回 ProjectileComponent 指标，以便调用方在必要时进行修改
    static ProjectileComponent&
    spawn_projectile(v2::ecs::World& world, v2::ecs::EntityHandle source_entity,
                     const std::string& projectile_id, const std::string& owner_user_id,
                     const std::string& target_user_id, std::int32_t start_x, std::int32_t start_y,
                     std::int32_t target_x, std::int32_t target_y, std::int32_t damage,
                     std::int32_t speed, std::int32_t aoe_radius = 0,
                     std::uint32_t duration_frames = 0);
};

} // namespace v2::battle
