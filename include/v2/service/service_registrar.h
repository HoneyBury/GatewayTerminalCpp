// 注册器在运行期间维护心跳，停止后撤销对同一服务地址的注册。
#pragma once

#include "v3/cluster/cluster_router.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace v2::service {

/// ClusterRouter的自动注册服务和心跳管理。
///
/// ServiceRegistrar将当地后端服务注册包装成：
///   - 开始时自动注册
///   - 在背景线程上定期更新心跳
///   - 定制健康检查回调
///   - 在停车场上进行了优雅的排空和注册取消)
///
/// 线程安全：用于控制标志std::atomic
/// 和用于追踪心跳时间的粘液。
///
/// 用法：
/// @code
///   auto registrar = std::make_shared<ServiceRegistrar>(
///       cluster_router, "login", "127.0.0.1", 9302);
///   registrar->set_health_check_fn([]() { return check_tcp_connect(...); });
///   registrar->start();
///   // ...
///   registrar->stop();
/// @endcode
class ServiceRegistrar {
  public:
    /// 建立一个登记员。
    /// @param router             在 ClusterRouter注册。
    /// @param service_name       服务类型 (e.g. "login", "room").
    /// @param host               这个服务实例的主机地址。
    /// @param port               这种服务实例的港口。
    /// @param node_name          单独的节点名称 (默认为 "host:port").
    /// @param heartbeat_interval 在心跳更新之间的间隔。
    ServiceRegistrar(v3::cluster::ClusterRouter& router, std::string service_name, std::string host,
                     std::uint16_t port, std::string node_name = "",
                     std::chrono::milliseconds heartbeat_interval = std::chrono::seconds(5));

    ~ServiceRegistrar();

    ServiceRegistrar(const ServiceRegistrar&) = delete;
    ServiceRegistrar& operator=(const ServiceRegistrar&) = delete;
    ServiceRegistrar(ServiceRegistrar&&) = delete;
    ServiceRegistrar& operator=(ServiceRegistrar&&) = delete;

    /// 在 ClusterRouter 上注册，然后开始心跳线。
    void start();

    /// 标记排空，取消注册，停止心跳线程。
    void stop();

    /// 设置一个定制的健康检查回调。
    /// 如果它返回false,心跳会更新NOT
    /// ,并且ClusterRouter最终将通过自己的健
    /// 康检查周期标记该病例不健康。
    void set_health_check_fn(std::function<bool()> fn);

    /// 如果实例目前已注册，返回true.
    bool is_registered() const {
        return registered_.load(std::memory_order_acquire);
    }

    /// 返回 true 如果实例已注册并被认为是健康的。
    bool is_healthy() const;

    const std::string& service_name() const {
        return service_name_;
    }
    const std::string& host() const {
        return host_;
    }
    std::uint16_t port() const {
        return port_;
    }

  private:
    void heartbeat_loop();

    v3::cluster::ClusterRouter& router_;
    std::string service_name_;
    std::string host_;
    std::uint16_t port_;
    std::string node_name_;
    std::chrono::milliseconds heartbeat_interval_;
    std::function<bool()> health_check_fn_;
    mutable std::mutex mutex_;
    std::condition_variable heartbeat_cv_;
    std::atomic<bool> running_{false};
    std::atomic<bool> registered_{false};
    std::thread heartbeat_thread_;
    std::chrono::steady_clock::time_point last_heartbeat_;
};

} // namespace v2::service
