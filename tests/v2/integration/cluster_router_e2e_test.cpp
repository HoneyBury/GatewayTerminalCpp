// 将真实服务实例注册到集群路由，验证轮转、健康变化和摘流后的选择结果。
// 3.0.0 E2E:集群路由器整合测试。
//
// 测试范围：
//   - 在多个实例之间轮询，实现负载均衡。
//   - 健康/不健康的状态过渡
//   - 通过 ClusterRouter::run_health_checks()进行健康检查自动检测
//   - GatewayServiceBridge::resolve_backend()集成
//
// 这些测试直接在 ClusterRouter 和 GatewayServiceBridge 上运行，
// 而不需要真正的插座连接。

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "v2/gateway/gateway_service_bridge.h"
#include "v3/cluster/cluster_router.h"

using namespace v3::cluster;
using namespace v2::gateway;

// ─── 测试1:多个实例的轮盘 ──────────────────────────

TEST(ClusterRouterE2ETest, RoundRobinAcrossMultipleLoginInstances) {
    ClusterRouter router;

    // 注册2 个登录实例
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.1", .port = 9302, .node_name = "login-1"},
        .service_name = "login",
    });
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.2", .port = 9302, .node_name = "login-2"},
        .service_name = "login",
    });

    // 前两个发现应返回不同实例(圆-robin)
    auto d1 = router.discover("login");
    ASSERT_TRUE(d1.has_value());
    auto d2 = router.discover("login");
    ASSERT_TRUE(d2.has_value());

    // 圆旋宾：它们应该不同
    EXPECT_NE(d1->node.node_name, d2->node.node_name);

    // 第三个发现包裹回头到第一个
    auto d3 = router.discover("login");
    ASSERT_TRUE(d3.has_value());
    EXPECT_EQ(d1->node.node_name, d3->node.node_name);
}

TEST(ClusterRouterE2ETest, RoundRobinSkipsUnhealthyInstances) {
    ClusterRouter router;

    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.1", .port = 9302, .node_name = "login-1"},
        .service_name = "login",
    });
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.2", .port = 9302, .node_name = "login-2"},
        .service_name = "login",
    });

    // 标记登录-1 为不健康
    NodeId n1{.host = "10.0.0.1", .port = 9302, .node_name = "login-1"};
    router.mark_unhealthy("login", n1);

    // 两个发现者都应该返回登录-2
    auto d1 = router.discover("login");
    ASSERT_TRUE(d1.has_value());
    EXPECT_EQ(d1->node.node_name, "login-2");

    auto d2 = router.discover("login");
    ASSERT_TRUE(d2.has_value());
    EXPECT_EQ(d2->node.node_name, "login-2");
}

// ─── 试验2:健康/不健康的转型 ────────────────────────────────

TEST(ClusterRouterE2ETest, UnhealthyNodeExcludedThenRecovered) {
    ClusterRouter router;

    NodeId node{.host = "10.0.0.1", .port = 9302, .node_name = "login-1"};
    router.register_service(ServiceInstance{
        .node = node,
        .service_name = "login",
    });

    // 最初健康
    EXPECT_TRUE(router.discover("login").has_value());

    // 标志不健康 → 不能再发现
    router.mark_unhealthy("login", node);
    EXPECT_FALSE(router.discover("login").has_value());

    // 标记恢复健康 → 可发现
    router.mark_healthy("login", node);
    EXPECT_TRUE(router.discover("login").has_value());
}

TEST(ClusterRouterE2ETest, DrainNodeExcludedUntilTimeout) {
    ClusterRouter router(HealthCheckConfig{
        .interval = std::chrono::milliseconds(100),
        .timeout = std::chrono::milliseconds(50),
        .failure_threshold = 1,
        .recovery_threshold = 1,
        .drain_timeout = std::chrono::milliseconds(50),
    });

    NodeId node{.host = "10.0.0.1", .port = 9302, .node_name = "login-1"};
    router.register_service(ServiceInstance{
        .node = node,
        .service_name = "login",
    });

    // 开始排空 →无法发现
    router.start_drain("login", node);
    EXPECT_FALSE(router.discover("login").has_value());

    // 等待排空时间
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 进行健康检查 →排泄时间应该标记为不健康
    router.run_health_checks();

    // 仍然无法发现 (现在不健康，而不是排空)
    EXPECT_FALSE(router.discover("login").has_value());
}

// ─── 测试3:健康检查自动检测 ──────────────────────────────────

TEST(ClusterRouterE2ETest, HealthCheckMarksUnhealthyAndRecovers) {
    ClusterRouter router;
    router.set_health_check([](const NodeId&) { return false; }); // 总是失败

    NodeId node{.host = "10.0.0.1", .port = 9302, .node_name = "login-1"};
    router.register_service(ServiceInstance{
        .node = node,
        .service_name = "login",
    });

    // 最初健康
    EXPECT_TRUE(router.discover("login").has_value());

    // 进行足够多次健康检查，以超过 failure_threshold (默认3)
    router.run_health_checks(); // 失败#1
    router.run_health_checks(); // 失败#2
    router.run_health_checks(); // 失败#3 →应该转向不健康
    EXPECT_FALSE(router.discover("login").has_value());

    // 现在让健康检查通过
    router.set_health_check([](const NodeId&) { return true; }); // 总是通过
    router.run_health_checks();                                  // 成功#1.
    router.run_health_checks();                                  // 成功#2 →应该恢复
    EXPECT_TRUE(router.discover("login").has_value());
}

TEST(ClusterRouterE2ETest, HealthCheckPerNodeIndependence) {
    ClusterRouter router;
    bool node1_healthy = true;
    bool node2_healthy = true;

    router.set_health_check([&](const NodeId& n) -> bool {
        if (n.node_name == "room-1")
            return node1_healthy;
        if (n.node_name == "room-2")
            return node2_healthy;
        return true;
    });

    NodeId n1{.host = "10.0.0.1", .port = 9402, .node_name = "room-1"};
    NodeId n2{.host = "10.0.0.2", .port = 9402, .node_name = "room-2"};
    router.register_service(ServiceInstance{.node = n1, .service_name = "room"});
    router.register_service(ServiceInstance{.node = n2, .service_name = "room"});

    // 两者都很健康
    auto d = router.discover("room");
    ASSERT_TRUE(d.has_value());

    // 放下第一间房间
    node1_healthy = false;
    for (int i = 0; i < 3; ++i)
        router.run_health_checks();

    // 应该找到第二个房间。
    d = router.discover("room");
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d->node.node_name, "room-2");

    // 放下第二间房间。
    node2_healthy = false;
    for (int i = 0; i < 3; ++i)
        router.run_health_checks();

    // 没有健康的房间
    EXPECT_FALSE(router.discover("room").has_value());

    // 恢复室-1
    node1_healthy = true;
    for (int i = 0; i < 2; ++i)
        router.run_health_checks();
    EXPECT_TRUE(router.discover("room").has_value());
}

// ─── 测试4:与 ClusterRouter 的网关服务桥梁集成 ─────────

TEST(ClusterRouterE2ETest, GatewayBridgeUsesClusterRouterWhenSet) {
    auto bridge = std::make_unique<GatewayServiceBridge>();
    auto router = std::make_shared<ClusterRouter>();

    // 在集群中注册登录后端
    router->register_service(ServiceInstance{
        .node = {.host = "192.168.1.100", .port = 9302, .node_name = "login-prod-1"},
        .service_name = "login",
    });

    // 设置集群路由器在桥上
    bridge->set_cluster_router(router);

    // 桥应该从集群路由器发现
    auto resolved = bridge->resolve_backend(v2::service::ServiceId::kLogin);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(resolved->from_cluster);
    EXPECT_EQ(resolved->config.host, "192.168.1.100");
    EXPECT_EQ(resolved->config.port, 9302);
}

TEST(ClusterRouterE2ETest, GatewayBridgeFallsBackToStaticWhenClusterRouterReturnsNone) {
    auto bridge = std::make_unique<GatewayServiceBridge>(
        GatewayServiceBridge::BackendConfig{.host = "127.0.0.1", .port = 9302}, std::nullopt,
        std::nullopt, std::nullopt, std::nullopt);

    auto router = std::make_shared<ClusterRouter>();
    router->register_service(ServiceInstance{
        .node = {.host = "10.0.0.1", .port = 9302, .node_name = "login-1"},
        .service_name = "login",
    });

    // 标记集群实例不健康，所以发现() 返回 nullopt
    router->mark_unhealthy("login",
                           NodeId{.host = "10.0.0.1", .port = 9302, .node_name = "login-1"});
    bridge->set_cluster_router(router);

    // 桥应该恢复到静态配置，因为集群路由器返回没有
    auto resolved = bridge->resolve_backend(v2::service::ServiceId::kLogin);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_FALSE(resolved->from_cluster);
    EXPECT_EQ(resolved->config.host, "127.0.0.1");
    EXPECT_EQ(resolved->config.port, 9302);
}

TEST(ClusterRouterE2ETest, GatewayBridgeReturnsNulloptWhenBothClusterAndStaticEmpty) {
    auto bridge = std::make_unique<GatewayServiceBridge>();
    auto router = std::make_shared<ClusterRouter>();

    // 设置集群路由器，但没有记录任何东西
    bridge->set_cluster_router(router);

    // 在集群中没有登录和没有静态配置
    auto resolved = bridge->resolve_backend(v2::service::ServiceId::kLogin);
    EXPECT_FALSE(resolved.has_value());
}

TEST(ClusterRouterE2ETest, GatewayBridgeClusterRouterShardAffinity) {
    auto router = std::make_shared<ClusterRouter>();

    // 注册不同节点名称的3 个房间实例
    router->register_service(ServiceInstance{
        .node = {.host = "10.0.0.1", .port = 9402, .node_name = "room-alpha"},
        .service_name = "room",
    });
    router->register_service(ServiceInstance{
        .node = {.host = "10.0.0.2", .port = 9402, .node_name = "room-beta"},
        .service_name = "room",
    });
    router->register_service(ServiceInstance{
        .node = {.host = "10.0.0.3", .port = 9402, .node_name = "room-gamma"},
        .service_name = "room",
    });

    // 没有ShardRouter,resolve_backend通过发现()使用圆形 robin
    auto bridge = std::make_unique<GatewayServiceBridge>();
    bridge->set_cluster_router(router);
    bridge->update_backend_config(
        v2::service::ServiceId::kRoom,
        GatewayServiceBridge::BackendConfig{.host = "127.0.0.1", .port = 9402});

    auto r1 = bridge->resolve_backend(v2::service::ServiceId::kRoom);
    ASSERT_TRUE(r1.has_value());
    EXPECT_TRUE(r1->from_cluster);

    auto r2 = bridge->resolve_backend(v2::service::ServiceId::kRoom);
    ASSERT_TRUE(r2.has_value());
    EXPECT_TRUE(r2->from_cluster);

    // 圆 robin:它们应该指向不同的节点
    EXPECT_NE(r1->config.host, r2->config.host);
}

// ─── 测试5:多服务发现 ──────────────────────────────────────

TEST(ClusterRouterE2ETest, MultipleServiceTypesDiscoveredIndependently) {
    ClusterRouter router;

    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.1", .port = 9302, .node_name = "login-1"},
        .service_name = "login",
    });
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.2", .port = 9402, .node_name = "room-1"},
        .service_name = "room",
    });
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.3", .port = 9502, .node_name = "battle-1"},
        .service_name = "battle",
    });

    EXPECT_EQ(router.total_services(), 3U);
    EXPECT_EQ(router.healthy_count("login"), 1U);
    EXPECT_EQ(router.healthy_count("room"), 1U);
    EXPECT_EQ(router.healthy_count("battle"), 1U);
    EXPECT_EQ(router.healthy_count("match"), 0U);
    EXPECT_EQ(router.healthy_count("leaderboard"), 0U);

    // 标记房间不健康只有房间数量下降
    router.mark_unhealthy("room", NodeId{.host = "10.0.0.2", .port = 9402, .node_name = "room-1"});
    EXPECT_EQ(router.healthy_count("login"), 1U);
    EXPECT_EQ(router.healthy_count("room"), 0U);
    EXPECT_EQ(router.healthy_count("battle"), 1U);
}

// ─── 测试6:discover_all返回所有健康病例 ───────────────────

TEST(ClusterRouterE2ETest, DiscoverAllReturnsOnlyHealthy) {
    ClusterRouter router;

    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.1", .port = 9302, .node_name = "login-1"},
        .service_name = "login",
    });
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.2", .port = 9302, .node_name = "login-2"},
        .service_name = "login",
    });
    router.register_service(ServiceInstance{
        .node = {.host = "10.0.0.3", .port = 9302, .node_name = "login-3"},
        .service_name = "login",
    });

    auto all = router.discover_all("login");
    EXPECT_EQ(all.size(), 3U);

    // 标记登录-2 为不健康
    router.mark_unhealthy("login",
                          NodeId{.host = "10.0.0.2", .port = 9302, .node_name = "login-2"});

    all = router.discover_all("login");
    ASSERT_EQ(all.size(), 2U);
    EXPECT_NE(all[0].node.node_name, "login-2");
    EXPECT_NE(all[1].node.node_name, "login-2");
}
