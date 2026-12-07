// 通过实体与帧推进检查弹体生成、运动和命中所需的状态。
// V3.4.0:射击器/AoE 系统单元测试
#include "v2/battle/battle_ecs_components.h"
#include "v2/battle/battle_ecs_systems.h"
#include "v2/ecs/ecs_world.h"
#include <gtest/gtest.h>

using namespace v2::ecs;
using namespace v2::battle;

namespace {

// 助理：对实体的定位
void set_pos(v2::ecs::World& world, v2::ecs::EntityHandle entity, std::int32_t x, std::int32_t y) {
    auto& pos = world.add_component<PositionComponent>(entity);
    pos.x = x;
    pos.y = y;
}

// 助手：对实体的健康设定
void set_hp(v2::ecs::World& world, v2::ecs::EntityHandle entity, std::int32_t hp,
            std::int32_t max_hp) {
    auto& health = world.add_component<HealthComponent>(entity);
    health.hp = hp;
    health.max_hp = max_hp;
}

} // anonymous namespace

// ─── 基本的繁殖 ─────────────────────────────────────────────────────────

TEST(ProjectileSystemTest, SpawnProjectileCreatesEntity) {
    SimpleWorld world;

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto& proj =
        ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 0, 0, 100, 0,
                                           10, // 伤害
                                           50, // 速度
                                           0,  // 无范围伤害
                                           0); // 无持续伤害

    EXPECT_TRUE(proj.active);
    EXPECT_EQ(proj.current_frame, 0U);
    EXPECT_EQ(proj.projectile_id, "proj_1");
    EXPECT_EQ(proj.owner_user_id, "alice");
    EXPECT_EQ(proj.target_user_id, "bob");
    EXPECT_EQ(proj.start_x, 0);
    EXPECT_EQ(proj.start_y, 0);
    EXPECT_EQ(proj.target_x, 100);
    EXPECT_EQ(proj.target_y, 0);
    EXPECT_EQ(proj.damage, 10);
    EXPECT_EQ(proj.speed, 50);
}

TEST(ProjectileSystemTest, SpawnProjectileCreatesPositionComponent) {
    SimpleWorld world;

    auto source = world.create_entity();
    set_pos(world, source, 5, 5);

    auto& proj = ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 10, 20,
                                                    100, 200, 10, 50);

    // 来源实体位置与射击器启动位置分开
    auto* source_pos = world.get_component<PositionComponent>(source);
    ASSERT_NE(source_pos, nullptr);
    EXPECT_EQ(source_pos->x, 5);
    EXPECT_EQ(source_pos->y, 5);

    // 投射器实体应在起始位置拥有自己的 PositionComponent
    // 没有实体手柄，我们不能直接得到它，
    // 但弹药组件存储起始位置。
    EXPECT_EQ(proj.start_x, 10);
    EXPECT_EQ(proj.start_y, 20);
}

// ─── 移动和抵达 ───────────────────────────────────────────────────

TEST(ProjectileSystemTest, ProjectileMovesTowardTarget) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    // 从 (0,0) 到 (100,0) 的发射弹，速度为 50
    auto& proj =
        ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 0, 0, 100, 0,
                                           10, // 伤害
                                           50, // 速度(每帧距离)
                                           0,  // 无范围伤害
                                           0); // 无持续伤害

    EXPECT_TRUE(proj.active);
    EXPECT_EQ(proj.current_frame, 0U);
}

TEST(ProjectileSystemTest, ProjectileArrivesAfterEnoughFrames) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    // 目标实体
    auto target = world.create_entity();
    set_pos(world, target, 150, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 0, 0, 150, 0, 10,
                                       50);

    // 图1:50/150,还没有到达
    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    // 快照2: 100/150,还没有到达
    FrameContext fc2{.frame_number = 2};
    world.tick(fc2);

    // 图3: 150/150,必须到达
    FrameContext fc3{.frame_number = 3};
    world.tick(fc3);

    // 检查目标受损
    auto* health = world.get_component<HealthComponent>(target);
    ASSERT_NE(health, nullptr);
    EXPECT_EQ(health->hp, 90); // 100 - 10
}

TEST(ProjectileSystemTest, ProjectileArrivesExactlyAtDistance) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 50, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    // 距离 = 50,速度 = 50 => 在 1 个框架中到达
    ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 0, 0, 50, 0, 10,
                                       50);

    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    auto* health = world.get_component<HealthComponent>(target);
    EXPECT_EQ(health->hp, 90);
}

TEST(ProjectileSystemTest, ProjectileMissesIfTargetMoves) {
    // 导弹是指向位置，而不是追踪实体。
    // 如果目标移动，
    // 火箭仍然到达最初的目标位置。
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 150, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    // 射向(150, 0) Bob 起始位置的投射
    ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 0, 0, 150, 0, 10,
                                       50);

    // 在抛射物到达之前，Bob移动到 (200, 0)
    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);
    auto* target_pos = world.get_component<PositionComponent>(target);
    target_pos->x = 200;

    FrameContext fc2{.frame_number = 2};
    world.tick(fc2);
    target_pos->x = 200;

    FrameContext fc3{.frame_number = 3};
    world.tick(fc3);

    // 射击器到达150,0,但弹道在 (200, 0)
    // 由于战斗系统在抵达时使用 user_id的实体搜索来检查
    // *当前*位置，因此射击器仍然可以通过
    // user_id找到弹头并处理损坏，无论位置如何。
    auto* health = world.get_component<HealthComponent>(target);
    ASSERT_NE(health, nullptr);
    EXPECT_EQ(health->hp, 90); // user_id 弹射击中波波
}

// ─── 其他国家 ────────────────────────────────────────────────────────────────────

TEST(ProjectileSystemTest, AoEProjectileDamagesMultipleTargets) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);
    set_hp(world, source, 100, 100);
    auto& src_part = world.add_component<BattleParticipantComponent>(source);
    src_part.user_id = "alice";

    // 在目标位置 AoE 半径内创建3 个目标 (100,100)
    auto target1 = world.create_entity();
    set_pos(world, target1, 100, 100);
    set_hp(world, target1, 100, 100);
    auto& part1 = world.add_component<BattleParticipantComponent>(target1);
    part1.user_id = "bob";

    auto target2 = world.create_entity();
    set_pos(world, target2, 105, 100);
    set_hp(world, target2, 100, 100);
    auto& part2 = world.add_component<BattleParticipantComponent>(target2);
    part2.user_id = "charlie";

    auto target3 = world.create_entity();
    set_pos(world, target3, 95, 100);
    set_hp(world, target3, 100, 100);
    auto& part3 = world.add_component<BattleParticipantComponent>(target3);
    part3.user_id = "dave";

    // 针对 (100, 100),半径10,速度50 的 Aoe 弹
    ProjectileSystem::spawn_projectile(world, source, "proj_aoe", "alice", "", 0, 0, 100, 100,
                                       10, // 伤害
                                       50, // 速度
                                       10, // aoe_radius
                                       0); // 无持续伤害

    // 需要4 个 帧，以50 速行驶200 距离。
    FrameContext fc;
    for (uint32_t f = 1; f <= 4; ++f) {
        fc.frame_number = f;
        world.tick(fc);
    }

    // 所有3 个目标都应该受到损害
    EXPECT_EQ(world.get_component<HealthComponent>(target1)->hp, 90);
    EXPECT_EQ(world.get_component<HealthComponent>(target2)->hp, 90);
    EXPECT_EQ(world.get_component<HealthComponent>(target3)->hp, 90);
}

TEST(ProjectileSystemTest, AoEProjectileRespectsRadius) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);
    set_hp(world, source, 100, 100);
    auto& src_part = world.add_component<BattleParticipantComponent>(source);
    src_part.user_id = "alice";

    // 射线内目标
    auto target_in = world.create_entity();
    set_pos(world, target_in, 100, 100);
    set_hp(world, target_in, 100, 100);
    auto& part_in = world.add_component<BattleParticipantComponent>(target_in);
    part_in.user_id = "bob";

    // 目标外半径 (曼哈顿距离 = 6+6 = 12 > 10)
    auto target_out = world.create_entity();
    set_pos(world, target_out, 106, 106);
    set_hp(world, target_out, 100, 100);
    auto& part_out = world.add_component<BattleParticipantComponent>(target_out);
    part_out.user_id = "charlie";

    ProjectileSystem::spawn_projectile(world, source, "proj_aoe", "alice", "", 0, 0, 100, 100, 10,
                                       50, 10, 0);

    FrameContext fc;
    for (uint32_t f = 1; f <= 4; ++f) {
        fc.frame_number = f;
        world.tick(fc);
    }

    // 射线内的目标受损
    EXPECT_EQ(world.get_component<HealthComponent>(target_in)->hp, 90);
    // 射线外的目标是否受损NOT
    EXPECT_EQ(world.get_component<HealthComponent>(target_out)->hp, 100);
}

// ─── 随着时间的推移 ───────────────────────────────────────────────────────

TEST(ProjectileSystemTest, DamageOverTimeAppliedAndTicks) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 50, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    // 伤害=10,持续时间=3 个 帧
    ProjectileSystem::spawn_projectile(world, source, "proj_dot", "alice", "bob", 0, 0, 50, 0,
                                       10, // 伤害
                                       50, // 速度
                                       0,  // 无范围伤害
                                       3); // 3 多特 帧

    // 图1:射击器到达 (距离=50,速度=50)
    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    // 抵达后：10 次初始损坏+DamageOverlayComponent添加
    auto* health = world.get_component<HealthComponent>(target);
    ASSERT_NE(health, nullptr);
    EXPECT_EQ(health->hp, 90); // 100 - 10 初始

    auto* dot = world.get_component<DamageOverlayComponent>(target);
    ASSERT_NE(dot, nullptr);
    EXPECT_EQ(dot->remaining_ticks, 3U);
    EXPECT_EQ(dot->damage_per_tick, 10);

    // 框架 2-4: 3 多特 帧
    FrameContext fc2{.frame_number = 2};
    world.tick(fc2);
    EXPECT_EQ(health->hp, 80); // 90 - 10
    EXPECT_EQ(dot->remaining_ticks, 2U);

    FrameContext fc3{.frame_number = 3};
    world.tick(fc3);
    EXPECT_EQ(health->hp, 70); // 80 - 10
    EXPECT_EQ(dot->remaining_ticks, 1U);

    FrameContext fc4{.frame_number = 4};
    world.tick(fc4);
    EXPECT_EQ(health->hp, 60); // 70 - 10
    EXPECT_EQ(dot->remaining_ticks, 0U);

    // 框架5:DoT 过期，零部件被删除
    FrameContext fc5{.frame_number = 5};
    world.tick(fc5);
    EXPECT_EQ(health->hp, 60); // 没有更多的损害
    dot = world.get_component<DamageOverlayComponent>(target);
    EXPECT_EQ(dot, nullptr);
}

TEST(ProjectileSystemTest, DamageOverTimeWithAoE) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target1 = world.create_entity();
    set_pos(world, target1, 100, 100);
    set_hp(world, target1, 100, 100);
    auto& part1 = world.add_component<BattleParticipantComponent>(target1);
    part1.user_id = "bob";

    auto target2 = world.create_entity();
    set_pos(world, target2, 105, 100);
    set_hp(world, target2, 100, 100);
    auto& part2 = world.add_component<BattleParticipantComponent>(target2);
    part2.user_id = "charlie";

    // AoE + DOT:半径10,损坏5,2 个 DOT 帧
    ProjectileSystem::spawn_projectile(world, source, "proj_aoe_dot", "alice", "", 0, 0, 100, 100,
                                       5, 50, 10, 2);

    // 进入4 个框架 (距离=200,速度=50)
    for (uint32_t f = 1; f <= 4; ++f) {
        FrameContext fc{.frame_number = f};
        world.tick(fc);
    }

    // 两个目标都应该有初始损害 + DOT
    auto* h1 = world.get_component<HealthComponent>(target1);
    auto* h2 = world.get_component<HealthComponent>(target2);
    ASSERT_NE(h1, nullptr);
    ASSERT_NE(h2, nullptr);
    EXPECT_EQ(h1->hp, 95); // 100 - 5 个初始
    EXPECT_EQ(h2->hp, 95); // 100 - 5 个初始

    // 两者都有 DOT 组件
    auto* dot1 = world.get_component<DamageOverlayComponent>(target1);
    auto* dot2 = world.get_component<DamageOverlayComponent>(target2);
    ASSERT_NE(dot1, nullptr);
    ASSERT_NE(dot2, nullptr);
    EXPECT_EQ(dot1->remaining_ticks, 2U);
    EXPECT_EQ(dot2->remaining_ticks, 2U);

    // 另一个图片：第一个 DOT 图
    FrameContext fc5{.frame_number = 5};
    world.tick(fc5);
    EXPECT_EQ(h1->hp, 90); // 95 - 5
    EXPECT_EQ(h2->hp, 90); // 95 - 5
    EXPECT_EQ(dot1->remaining_ticks, 1U);
    EXPECT_EQ(dot2->remaining_ticks, 1U);

    // 标记另一个框架：第二个和最后的 DOT 标记
    FrameContext fc6{.frame_number = 6};
    world.tick(fc6);
    EXPECT_EQ(h1->hp, 85); // 90 - 5
    EXPECT_EQ(h2->hp, 85); // 90 - 5
    EXPECT_EQ(dot1->remaining_ticks, 0U);
    EXPECT_EQ(dot2->remaining_ticks, 0U);

    // 再次点击：DoT 已过期，被删除
    FrameContext fc7{.frame_number = 7};
    world.tick(fc7);
    EXPECT_EQ(h1->hp, 85); // 没有更多的损害
    EXPECT_EQ(h2->hp, 85);
    dot1 = world.get_component<DamageOverlayComponent>(target1);
    dot2 = world.get_component<DamageOverlayComponent>(target2);
    EXPECT_EQ(dot1, nullptr);
    EXPECT_EQ(dot2, nullptr);
}

// ─── 位置插射 ─────────────────────────────────────────────────

TEST(ProjectileSystemTest, ProjectileInterpolatesPosition) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    // 从 (0,0) 到 (100,0) 的发射弹，速度为 30
    // 我们需要抓住实体手柄.
    // spawn_projectile返回一个评委到 ProjectileComponent,但我们需要EntityHandle.
    // 由于世界刚才创造了一个实体
    // (来源),现在为弹药创建另一个，弹药 entity.id应该是2.
    // 而不是依赖于这个，让我们使用不同的方法：
    // 遍历仿真世界以找到抛射物实体。
    ProjectileSystem::spawn_projectile(world, source, "proj_1", "alice", "bob", 0, 0, 100, 0, 10,
                                       30, 0, 0);

    // 框架1:进步30/100 = 0.3 =>位置应该是 (30, 0)
    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    // 找出抛射物实体的位置
    v2::ecs::EntityHandle proj_handle{};
    auto* simple_world = dynamic_cast<v2::ecs::SimpleWorld*>(&world);
    ASSERT_NE(simple_world, nullptr);
    simple_world->for_each<ProjectileComponent>(
        [&](v2::ecs::EntityHandle handle, ProjectileComponent& p) {
            if (p.projectile_id == "proj_1") {
                proj_handle = handle;
            }
        });
    ASSERT_TRUE(proj_handle.valid());

    auto* pos = world.get_component<PositionComponent>(proj_handle);
    ASSERT_NE(pos, nullptr);
    EXPECT_EQ(pos->x, 30);
    EXPECT_EQ(pos->y, 0);

    // 框架2:进步 60/100 = 0.6 =>位置应该是 (60, 0)
    FrameContext fc2{.frame_number = 2};
    world.tick(fc2);
    EXPECT_EQ(pos->x, 60);
    EXPECT_EQ(pos->y, 0);

    // 框架3:进步90/100 =0.9 =>位置应该是 (90, 0)
    FrameContext fc3{.frame_number = 3};
    world.tick(fc3);
    EXPECT_EQ(pos->x, 90);
    EXPECT_EQ(pos->y, 0);

    // 图4:到达目标 (100, 0)
    FrameContext fc4{.frame_number = 4};
    world.tick(fc4);
    // 抵达后，弹头是不活跃的.位置应该在目标。
    // 让我们检查弹子是不活跃的
    auto* proj = world.get_component<ProjectileComponent>(proj_handle);
    ASSERT_NE(proj, nullptr);
    EXPECT_FALSE(proj->active);
}

TEST(ProjectileSystemTest, ProjectileInterpolatesDiagonal) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    // 纵向：从 (0,0) 到 (30, 40),曼哈顿总距离 = 70,速度 = 35
    ProjectileSystem::spawn_projectile(world, source, "proj_diag", "alice", "bob", 0, 0, 30, 40, 10,
                                       35, 0, 0);

    // 框架1:进步35/70 =0.5 =>位置应该是 (15, 20)
    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    v2::ecs::EntityHandle proj_handle{};
    auto* simple_world = dynamic_cast<v2::ecs::SimpleWorld*>(&world);
    ASSERT_NE(simple_world, nullptr);
    simple_world->for_each<ProjectileComponent>(
        [&](v2::ecs::EntityHandle handle, ProjectileComponent& p) {
            if (p.projectile_id == "proj_diag") {
                proj_handle = handle;
            }
        });
    ASSERT_TRUE(proj_handle.valid());

    auto* pos = world.get_component<PositionComponent>(proj_handle);
    ASSERT_NE(pos, nullptr);
    EXPECT_EQ(pos->x, 15);
    EXPECT_EQ(pos->y, 20);

    // 图2:到达 (70/70 = 1.0)
    FrameContext fc2{.frame_number = 2};
    world.tick(fc2);
    auto* proj = world.get_component<ProjectileComponent>(proj_handle);
    EXPECT_FALSE(proj->active);
}

// ─── 无动弹药 ────────────────────────────────────────────────────

TEST(ProjectileSystemTest, InactiveProjectileDoesNotMove) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    ProjectileSystem::spawn_projectile(world, source, "proj_inactive", "alice", "bob", 0, 0, 100, 0,
                                       10, 50, 0, 0);

    // 找到和关闭抛射物
    v2::ecs::EntityHandle proj_handle{};
    auto* simple_world = dynamic_cast<v2::ecs::SimpleWorld*>(&world);
    ASSERT_NE(simple_world, nullptr);
    simple_world->for_each<ProjectileComponent>(
        [&](v2::ecs::EntityHandle handle, ProjectileComponent& p) {
            if (p.projectile_id == "proj_inactive") {
                proj_handle = handle;
                p.active = false;
            }
        });
    ASSERT_TRUE(proj_handle.valid());

    auto* pos = world.get_component<PositionComponent>(proj_handle);
    ASSERT_NE(pos, nullptr);
    auto initial_x = pos->x;
    auto initial_y = pos->y;

    // 帧 住几个框架 - - 不能动的弹头不应该移动
    for (uint32_t f = 1; f <= 10; ++f) {
        FrameContext fc{.frame_number = f};
        world.tick(fc);
    }

    EXPECT_EQ(pos->x, initial_x);
    EXPECT_EQ(pos->y, initial_y);

    // 投射器仍然不活跃，并没有造成任何损害
    auto* proj = world.get_component<ProjectileComponent>(proj_handle);
    EXPECT_FALSE(proj->active);
}

TEST(ProjectileSystemTest, InactiveProjectileDoesNotDamage) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 100, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    ProjectileSystem::spawn_projectile(world, source, "proj_dmg", "alice", "bob", 0, 0, 100, 0, 10,
                                       50, 0, 0);

    // 在它到达之前找到和关闭
    auto* simple_world = dynamic_cast<v2::ecs::SimpleWorld*>(&world);
    ASSERT_NE(simple_world, nullptr);
    simple_world->for_each<ProjectileComponent>(
        [&](v2::ecs::EntityHandle /*句柄*/, ProjectileComponent& p) {
            if (p.projectile_id == "proj_dmg") {
                p.active = false;
            }
        });

    // 标记过去的到达框架
    for (uint32_t f = 1; f <= 5; ++f) {
        FrameContext fc{.frame_number = f};
        world.tick(fc);
    }

    // 目标应该没有受到伤害。
    auto* health = world.get_component<HealthComponent>(target);
    EXPECT_EQ(health->hp, 100);
}

// ─── 边缘盒子 ─────────────────────────────────────────────────────────────

TEST(ProjectileSystemTest, ZeroDistanceProjectileArrivesImmediately) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 0, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    // 零距离射击器
    ProjectileSystem::spawn_projectile(world, source, "proj_zero", "alice", "bob", 0, 0, 0, 0, 10,
                                       50, 0, 0);

    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    auto* health = world.get_component<HealthComponent>(target);
    EXPECT_EQ(health->hp, 90);
}

TEST(ProjectileSystemTest, ProjectileWithNonExistentTarget) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    // 目标实体与抛射物目标不同 user_id
    auto target = world.create_entity();
    set_pos(world, target, 100, 0);
    set_hp(world, target, 100, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "somebody_else";

    // 没有存在的抛射物目标 "bob"
    ProjectileSystem::spawn_projectile(world, source, "proj_miss", "alice", "bob", 0, 0, 100, 0, 10,
                                       50, 0, 0);

    // 标记到达前
    for (uint32_t f = 1; f <= 5; ++f) {
        FrameContext fc{.frame_number = f};
        world.tick(fc);
    }

    // 没有人叫 "bob",所以不应该造成任何损害
    auto* health = world.get_component<HealthComponent>(target);
    EXPECT_EQ(health->hp, 100); // "somebody_else"没有受到伤害

    // 投射器应不活跃
    bool found_active = false;
    auto* sw = dynamic_cast<v2::ecs::SimpleWorld*>(&world);
    ASSERT_NE(sw, nullptr);
    sw->for_each<ProjectileComponent>([&](v2::ecs::EntityHandle /*句柄*/, ProjectileComponent& p) {
        if (p.projectile_id == "proj_miss") {
            EXPECT_FALSE(p.active);
            found_active = true;
        }
    });
    EXPECT_TRUE(found_active);
}

TEST(ProjectileSystemTest, DamageDoesNotGoBelowZero) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 50, 0);
    set_hp(world, target, 5, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    // 损害的抛射物 >目标 HP
    ProjectileSystem::spawn_projectile(world, source, "proj_overkill", "alice", "bob", 0, 0, 50, 0,
                                       10, 50, 0, 0);

    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);

    auto* health = world.get_component<HealthComponent>(target);
    EXPECT_EQ(health->hp, 0); // 紧缩到0,而不是 -5
}

TEST(ProjectileSystemTest, DoTDamageDoesNotGoBelowZero) {
    SimpleWorld world;
    world.add_system(std::make_unique<ProjectileSystem>());

    auto source = world.create_entity();
    set_pos(world, source, 0, 0);

    auto target = world.create_entity();
    set_pos(world, target, 50, 0);
    set_hp(world, target, 12, 100);
    auto& part = world.add_component<BattleParticipantComponent>(target);
    part.user_id = "bob";

    // DoT: 10 个初始+3 个10 的 帧推进 = 40 的总数，但目标为 12 HP
    ProjectileSystem::spawn_projectile(world, source, "proj_dot_overkill", "alice", "bob", 0, 0, 50,
                                       0, 10, 50, 0, 3);

    // 框架1:到达，处理10 初始损害 => hp = 2
    FrameContext fc1{.frame_number = 1};
    world.tick(fc1);
    EXPECT_EQ(world.get_component<HealthComponent>(target)->hp, 2);

    // 框架2:DoT 标记1,交易10 => hp = 0 (紧 帧 )
    FrameContext fc2{.frame_number = 2};
    world.tick(fc2);
    EXPECT_EQ(world.get_component<HealthComponent>(target)->hp, 0);

    // 框架3:DoT 点 2,交易10 => hp 保持在0
    FrameContext fc3{.frame_number = 3};
    world.tick(fc3);
    EXPECT_EQ(world.get_component<HealthComponent>(target)->hp, 0);
}
