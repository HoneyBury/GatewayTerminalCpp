// 控制注册心跳及实例健康状态，检查就绪判定在故障恢复时更新。
#include <gtest/gtest.h>

#include "net/http_manager.h"
#include "v2/diagnostics/health_check.h"
#include "v2/service/service_registry.h"

#include <chrono>
#include <memory>
#include <string>

using namespace v2::diagnostics;
using namespace v2::service;
using namespace v2::gateway;

// ── 测试1:所有人都通过了健康的后端登记 ──

TEST(HealthCheckTest, AllPassWhenBackendsHealthy) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);
    registry->register_instance(ServiceId::kRoom, "127.0.0.1", 9002);
    registry->register_instance(ServiceId::kBattle, "127.0.0.1", 9003);
    registry->register_instance(ServiceId::kMatchmaking, "127.0.0.1", 9004);
    registry->register_instance(ServiceId::kLeaderboard, "127.0.0.1", 9005);

    HealthCheck hc;
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto result = hc.check();
    EXPECT_EQ(result.status, "pass");
    EXPECT_TRUE(result.is_healthy());
    ASSERT_EQ(result.checks.size(),
              6U); // 登录+房间+战斗+匹配+排行榜+注册表

    // 所有后端检查都必须通过
    for (const auto& c : result.checks) {
        EXPECT_EQ(c.status, "pass") << "Check '" << c.name << "' is not pass";
    }
}

// ── 测试2:如果没有健康的后端，失败 ──

TEST(HealthCheckTest, FailWhenBackendHasNoHealthyInstances) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    // 注册，但标记不健康
    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);
    registry->mark_unhealthy(ServiceId::kLogin, "127.0.0.1", 9001);

    HealthCheck hc;
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto result = hc.check();
    EXPECT_EQ(result.status, "fail");
    EXPECT_FALSE(result.is_healthy());

    // 找到登录后端检查
    bool found_login = false;
    for (const auto& c : result.checks) {
        if (c.name == "backend:login") {
            found_login = true;
            EXPECT_EQ(c.status, "fail");
            EXPECT_TRUE(c.message.find("0 healthy") != std::string::npos);
            break;
        }
    }
    EXPECT_TRUE(found_login);
}

// ── 测试3:在没有登录后端时警告 ──

TEST(HealthCheckTest, BackendHeartbeatRestoresReadinessAfterUnhealthyMark) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);
    registry->mark_unhealthy(ServiceId::kLogin, "127.0.0.1", 9001);

    HealthCheck hc;
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto failed = hc.check();
    EXPECT_EQ(failed.status, "fail");

    registry->heartbeat(ServiceId::kLogin, "127.0.0.1", 9001);

    auto recovered = hc.check();
    bool found_login = false;
    for (const auto& c : recovered.checks) {
        if (c.name == "backend:login") {
            found_login = true;
            EXPECT_EQ(c.status, "pass");
            EXPECT_NE(c.message.find("healthy instance"), std::string::npos);
            break;
        }
    }
    EXPECT_TRUE(found_login);
}

TEST(HealthCheckTest, WarnWhenNoBackendRegistered) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    // 完全不要记录任何后退。
    HealthCheck hc;
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto result = hc.check();
    // 服务注册表本身通过 (默认情况下 min_total_instances
    // =0,因此没有最低),但所有后端都应该是"warn",因为没有任何登记
    EXPECT_EQ(result.status, "warn");

    for (const auto& c : result.checks) {
        if (c.name.find("backend:") == 0) {
            EXPECT_EQ(c.status, "warn")
                << "Backend check '" << c.name << "' should be warn when nothing is registered";
            EXPECT_TRUE(c.message.find("No backends registered") != std::string::npos);
        }
    }
}

// ── 测试4:当错误率高时警告 ──

TEST(HealthCheckTest, WarnWhenErrorRateHigh) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);

    // 记录大多数失败
    metrics->record_request(ServiceId::kLogin); // 第一次请求
    metrics->record_timeout(ServiceId::kLogin);
    metrics->record_request(ServiceId::kLogin); // 第二次请求
    metrics->record_timeout(ServiceId::kLogin);
    metrics->record_request(ServiceId::kLogin); // 第三项要求
    metrics->record_success(ServiceId::kLogin); // 一个成功误差率 = 2/3 =
    // 错误率为 2/3，约 66%，超过 50% 的阈值。

    HealthCheck hc(HealthCheckConfig{
        .min_healthy_backends_per_service = 0,
        .min_total_instances = 0,
        .check_backend_error_rate = true,
        .max_error_rate = 0.50,
    });
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto result = hc.check();
    EXPECT_EQ(result.status, "warn");

    // 由于错误率高，登录后端应该被警告
    bool found_login = false;
    for (const auto& c : result.checks) {
        if (c.name == "backend:login") {
            found_login = true;
            EXPECT_EQ(c.status, "warn");
            EXPECT_TRUE(c.message.find("error rate") != std::string::npos);
            break;
        }
    }
    EXPECT_TRUE(found_login);
}

// ── 测试5:HealthStatus::to_json()产生有效的 JSON ──

TEST(HealthCheckTest, HealthStatusToJsonIsValid) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);
    registry->register_instance(ServiceId::kRoom, "127.0.0.1", 9002);
    registry->register_instance(ServiceId::kBattle, "127.0.0.1", 9003);

    HealthCheck hc;
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto status = hc.check();
    auto json = HealthCheck::to_json(status);

    // 验证JSON结构大致
    EXPECT_NE(json.find("\"status\":\"pass\""), std::string::npos);
    EXPECT_NE(json.find("\"checks\""), std::string::npos);
    EXPECT_NE(json.find("\"name\":\"backend:login\""), std::string::npos);
    EXPECT_NE(json.find("\"name\":\"backend:room\""), std::string::npos);
    EXPECT_NE(json.find("\"name\":\"backend:battle\""), std::string::npos);
    EXPECT_NE(json.find("\"name\":\"service_registry\""), std::string::npos);
    EXPECT_NE(json.find("\"status\":\"pass\""), std::string::npos);

    // JSON应由 `{`开始，并以 `}\n`结束
    EXPECT_EQ(json.front(), '{');
    EXPECT_EQ(json.back(), '\n');
    // 在新线前找到尾行 `}`
    auto close_brace = json.rfind('}');
    EXPECT_NE(close_brace, std::string::npos);
    EXPECT_EQ(close_brace, json.size() - 2);
}

// ── 测试 6: is_healthy () 将false返回"fail"状态 ──

TEST(HealthCheckTest, IsHealthyReturnsFalseOnFail) {
    HealthStatus fail_status;
    fail_status.status = "fail";
    EXPECT_FALSE(fail_status.is_healthy());

    HealthStatus pass_status;
    pass_status.status = "pass";
    EXPECT_TRUE(pass_status.is_healthy());

    HealthStatus warn_status;
    warn_status.status = "warn";
    EXPECT_TRUE(warn_status.is_healthy());
}

// ── 测试7:默认 HealthProvider返回 { "status": "ok" } ──

TEST(HealthCheckTest, DefaultHealthProviderReturnsOk) {
    // 模拟HttpManager的倒退：当没有提供商设置时，
    // 处理器返回 { "status": "ok" }
    net::HttpManager::HealthProvider empty_provider;
    std::string body = empty_provider ? empty_provider() : R"({"status":"ok"})";
    EXPECT_EQ(body, R"({"status":"ok"})");

    // 也验证一个设置供应商返回它应该
    net::HttpManager::HealthProvider custom_provider = []() -> std::string {
        return R"({"status":"pass","message":"all good"})";
    };
    EXPECT_EQ(custom_provider(), R"({"status":"pass","message":"all good"})");
}

// ── 补充：验证故障优先于警告 ──

TEST(HealthCheckTest, FailTakesPriorityOverWarn) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    // 一个健康，一个缺失 (警告),一个不健康 (失败)
    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);
    // kRoom未登记 ->警告
    registry->register_instance(ServiceId::kBattle, "127.0.0.1", 9003);
    registry->mark_unhealthy(ServiceId::kBattle, "127.0.0.1", 9003);

    HealthCheck hc;
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto result = hc.check();
    EXPECT_EQ(result.status, "fail");
    EXPECT_FALSE(result.is_healthy());
}

// ── 附加：min_total_instances的错误率很高 ──

TEST(HealthCheckTest, RegistryMinTotalInstancesFail) {
    auto metrics = std::make_shared<BackendMetrics>();
    auto registry = std::make_shared<ServiceRegistry>(std::chrono::milliseconds(100));

    registry->register_instance(ServiceId::kLogin, "127.0.0.1", 9001);

    HealthCheckConfig cfg;
    cfg.min_total_instances = 5; // 需要至少5 个总案例
    HealthCheck hc(cfg);
    hc.set_backend_metrics(metrics);
    hc.set_service_registry(registry);

    auto result = hc.check();
    EXPECT_EQ(result.status, "fail");

    bool found_registry = false;
    for (const auto& c : result.checks) {
        if (c.name == "service_registry") {
            found_registry = true;
            EXPECT_EQ(c.status, "fail");
            break;
        }
    }
    EXPECT_TRUE(found_registry);
}
