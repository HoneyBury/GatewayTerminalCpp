// 驱动 ECS 系统更新视野组件，核对范围边界和离线实体的可见性。
// V3.6.0: ECS -集成AOI系统测试
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>

#include "v2/aoi/aoi_system.h"
#include "v2/battle/battle_ecs_components.h"
#include "v2/ecs/ecs_world.h"

using v2::aoi::AoiSystem;
using v2::aoi::AoiViewComponent;
using v2::battle::BattleParticipantComponent;
using v2::battle::PositionComponent;
using v2::ecs::EntityHandle;
using v2::ecs::FrameContext;
using v2::ecs::SimpleWorld;

namespace {

// ─── 助手 ──────────────────────────────────────────────────────────

EntityHandle CreatePlayer(SimpleWorld& world, std::int32_t x, std::int32_t y) {
    auto e = world.create_entity();
    auto& pos = world.add_component<PositionComponent>(e);
    pos.x = x;
    pos.y = y;
    world.add_component<BattleParticipantComponent>(e);
    return e;
}

EntityHandle CreateOfflinePlayer(SimpleWorld& world, std::int32_t x, std::int32_t y) {
    auto e = world.create_entity();
    auto& pos = world.add_component<PositionComponent>(e);
    pos.x = x;
    pos.y = y;
    auto& p = world.add_component<BattleParticipantComponent>(e);
    p.online = false;
    return e;
}

EntityHandle CreatePositionOnly(SimpleWorld& world, std::int32_t x, std::int32_t y) {
    auto e = world.create_entity();
    auto& pos = world.add_component<PositionComponent>(e);
    pos.x = x;
    pos.y = y;
    return e;
}

void Tick(SimpleWorld& world, std::uint32_t frame = 1) {
    FrameContext ctx;
    ctx.frame_number = frame;
    world.tick(ctx);
}

bool ContainsId(const std::vector<v2::ecs::EntityId>& entities, v2::ecs::EntityId id) {
    return std::find(entities.begin(), entities.end(), id) != entities.end();
}

} // anonymous namespace

// ─── 可见性：范围内的实体 ──────────────────────────────────

TEST(V2AoiSystemTest, EntitiesInRangeAreVisible) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 150));

    auto e1 = CreatePlayer(*world, 50, 50);
    auto e2 = CreatePlayer(*world, 100, 100);

    Tick(*world);

    auto* v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->visible_count, 2U);
    EXPECT_TRUE(ContainsId(v1->visible_entities, e1.id));
    EXPECT_TRUE(ContainsId(v1->visible_entities, e2.id));

    auto* v2 = world->get_component<AoiViewComponent>(e2);
    ASSERT_NE(v2, nullptr);
    EXPECT_EQ(v2->visible_count, 2U);
    EXPECT_TRUE(ContainsId(v2->visible_entities, e1.id));
    EXPECT_TRUE(ContainsId(v2->visible_entities, e2.id));
}

// ─── 可见性：超出范围的实体 ──────────────────────────────

TEST(V2AoiSystemTest, EntitiesOutOfRangeNotVisible) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    auto e1 = CreatePlayer(*world, 50, 50);
    auto e2 = CreatePlayer(*world, 900, 900);

    Tick(*world);

    auto* v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->visible_count, 1U);
    EXPECT_TRUE(ContainsId(v1->visible_entities, e1.id));
    EXPECT_FALSE(ContainsId(v1->visible_entities, e2.id));

    auto* v2 = world->get_component<AoiViewComponent>(e2);
    ASSERT_NE(v2, nullptr);
    EXPECT_EQ(v2->visible_count, 1U);
    EXPECT_TRUE(ContainsId(v2->visible_entities, e2.id));
    EXPECT_FALSE(ContainsId(v2->visible_entities, e1.id));
}

// ─── 离线参与者处理 ──────────────────────────────────

TEST(V2AoiSystemTest, OfflineParticipantNotIncluded) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 150));

    auto e1 = CreatePlayer(*world, 50, 50);          // 在线
    auto e2 = CreateOfflinePlayer(*world, 100, 100); // 离线

    Tick(*world);

    // 在线参与者可以看到离线的 (它在网格中)
    auto* v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_TRUE(ContainsId(v1->visible_entities, e2.id));

    // 在线参与者永远不会得到其 AoiViewComponent的人口
    auto* v2 = world->get_component<AoiViewComponent>(e2);
    EXPECT_EQ(v2, nullptr);
}

// ─── 首帧创建 AoiViewComponent ─────────────────────────────

TEST(V2AoiSystemTest, ViewComponentCreatedOnFirstTick) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    auto e1 = CreatePlayer(*world, 50, 50);

    // 在任何 帧推进之前没有AoiViewComponent
    EXPECT_EQ(world->get_component<AoiViewComponent>(e1), nullptr);

    Tick(*world);

    // AoiViewComponent存在，并且在第一次 帧推进后被填埋
    auto* view = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->visible_count, 1U);
    EXPECT_TRUE(ContainsId(view->visible_entities, e1.id));
}

// ─── 运动驱动的可见性变化 ─────────────────────────────

TEST(V2AoiSystemTest, MovementUpdatesVisibility) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    auto e1 = CreatePlayer(*world, 50, 50);
    auto e2 = CreatePlayer(*world, 900, 900);

    Tick(*world);

    // 在移动之前：e2 很远
    auto* v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->visible_count, 1U);
    EXPECT_FALSE(ContainsId(v1->visible_entities, e2.id));

    // 移动 e2 到视野半径内 e1
    auto* pos2 = world->get_component<PositionComponent>(e2);
    ASSERT_NE(pos2, nullptr);
    pos2->x = 100;
    pos2->y = 100;

    Tick(*world, 2);

    // 移动后：e1 现在看到 e2
    v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->visible_count, 2U);
    EXPECT_TRUE(ContainsId(v1->visible_entities, e2.id));
}

// ─── 多个实体：集群+异端 ───────────────────────────────

TEST(V2AoiSystemTest, MultipleEntitiesVisibility) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    // 在世界中心附近聚集的5 个实体
    auto e1 = CreatePlayer(*world, 50, 50);
    auto e2 = CreatePlayer(*world, 80, 80);
    auto e3 = CreatePlayer(*world, 120, 120);
    auto e4 = CreatePlayer(*world, 60, 90);
    auto e5 = CreatePlayer(*world, 110, 70);
    // 一个远处的实体
    auto e6 = CreatePlayer(*world, 900, 900);

    Tick(*world);

    auto check_near = [&](EntityHandle handle) {
        auto* v = world->get_component<AoiViewComponent>(handle);
        ASSERT_NE(v, nullptr);
        EXPECT_EQ(v->visible_count, 5U);
        EXPECT_TRUE(ContainsId(v->visible_entities, e1.id));
        EXPECT_TRUE(ContainsId(v->visible_entities, e2.id));
        EXPECT_TRUE(ContainsId(v->visible_entities, e3.id));
        EXPECT_TRUE(ContainsId(v->visible_entities, e4.id));
        EXPECT_TRUE(ContainsId(v->visible_entities, e5.id));
        EXPECT_FALSE(ContainsId(v->visible_entities, e6.id));
    };

    check_near(e1);
    check_near(e2);
    check_near(e3);
    check_near(e4);
    check_near(e5);

    // 遥远的实体只能看到自己
    auto* v6 = world->get_component<AoiViewComponent>(e6);
    ASSERT_NE(v6, nullptr);
    EXPECT_EQ(v6->visible_count, 1U);
    EXPECT_TRUE(ContainsId(v6->visible_entities, e6.id));
}

// ─── 边缘案例：空/没有参与者的世界 ──────────────────────

TEST(V2AoiSystemTest, EmptyWorldNoCrash) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    EXPECT_NO_THROW(Tick(*world));
}

TEST(V2AoiSystemTest, WorldWithoutParticipantsNoCrash) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    auto e1 = CreatePositionOnly(*world, 50, 50);
    auto e2 = CreatePositionOnly(*world, 100, 100);

    EXPECT_NO_THROW(Tick(*world));

    // 没有BattleParticipantComponent意味着不应该存在 AoiViewComponent
    EXPECT_EQ(world->get_component<AoiViewComponent>(e1), nullptr);
    EXPECT_EQ(world->get_component<AoiViewComponent>(e2), nullptr);
}

// ─── 可配置的视图半径 ──────────────────────────────────────

TEST(V2AoiSystemTest, ViewRadiusConfigurable) {
    // 小半径：外面的实体是不可见的
    {
        auto world = std::make_unique<SimpleWorld>();
        world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 30));

        auto e1 = CreatePlayer(*world, 50, 50);
        auto e2 = CreatePlayer(*world, 250, 50);

        Tick(*world);

        auto* v1 = world->get_component<AoiViewComponent>(e1);
        ASSERT_NE(v1, nullptr);
        EXPECT_EQ(v1->visible_count, 1U);
        EXPECT_FALSE(ContainsId(v1->visible_entities, e2.id));
    }

    // 更大的半径：同一对变得可见于彼此
    {
        auto world = std::make_unique<SimpleWorld>();
        world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 200));

        auto e1 = CreatePlayer(*world, 50, 50);
        auto e2 = CreatePlayer(*world, 250, 50);

        Tick(*world);

        auto* v1 = world->get_component<AoiViewComponent>(e1);
        ASSERT_NE(v1, nullptr);
        EXPECT_EQ(v1->visible_count, 2U);
        EXPECT_TRUE(ContainsId(v1->visible_entities, e2.id));
    }
}

// ─── 每次视图重建：已过期的输入消失 ───────────────────

TEST(V2AoiSystemTest, AoiViewComponentClearedEachTick) {
    auto world = std::make_unique<SimpleWorld>();
    world->add_system(std::make_unique<AoiSystem>(1000, 1000, 100, 100));

    auto e1 = CreatePlayer(*world, 50, 50);
    auto e2 = CreatePlayer(*world, 100, 100);

    // 第一个提示：两人见面
    Tick(*world, 1);

    auto* v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->visible_count, 2U);
    EXPECT_TRUE(ContainsId(v1->visible_entities, e2.id));

    auto* v2 = world->get_component<AoiViewComponent>(e2);
    ASSERT_NE(v2, nullptr);
    EXPECT_EQ(v2->visible_count, 2U);
    EXPECT_TRUE(ContainsId(v2->visible_entities, e1.id));

    // 移动 e2 远
    auto* pos2 = world->get_component<PositionComponent>(e2);
    ASSERT_NE(pos2, nullptr);
    pos2->x = 900;
    pos2->y = 900;

    // 标签2:e1 的视图重建，e2 不再可见
    Tick(*world, 2);

    v1 = world->get_component<AoiViewComponent>(e1);
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->visible_count, 1U);
    EXPECT_FALSE(ContainsId(v1->visible_entities, e2.id));
    EXPECT_TRUE(ContainsId(v1->visible_entities, e1.id));
}
