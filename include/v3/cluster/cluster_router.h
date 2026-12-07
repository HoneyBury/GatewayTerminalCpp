// 节点状态用于筛选可用实例，路由策略从筛选结果中选择实际目标。
#pragma once
// 3.0.0 D1:集群路由器 — 跨节点服务发现和路由。

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace v3::cluster {

// ── 节点身份 ──────────────────────────────────────────────────────

struct NodeId {
    std::string host;
    std::uint16_t port = 0;
    std::string node_name; // 每个集群的独特性

    bool operator==(const NodeId& o) const {
        return node_name == o.node_name;
    }
    bool operator<(const NodeId& o) const {
        return node_name < o.node_name;
    }
};

// ── 服务实例 ───────────────────────────────────────────────────

enum class ServiceState : std::uint8_t {
    kUnknown = 0,
    kHealthy = 1,
    kUnhealthy = 2,
    kDraining = 3, // 关闭，不要路由新的请求
};

struct ServiceInstance {
    NodeId node;
    std::string service_name; // 服务名
    ServiceState state = ServiceState::kUnknown;
    std::chrono::steady_clock::time_point last_heartbeat{};
    std::chrono::steady_clock::time_point registered_at{};
    std::uint32_t weight = 1; // 加权圆柱形
};

// ── 路线表入口 ─────────────────────────────────────────────────

struct RouteEntry {
    std::string service_name;
    std::vector<ServiceInstance> instances; // 只有健康病例
    std::uint32_t round_robin_index = 0;    // 用于负载平衡

    [[nodiscard]] std::optional<ServiceInstance> next() const {
        if (instances.empty())
            return std::nullopt;
        return instances[round_robin_index % instances.size()];
    }
};

// ─── 卫生检查配置 ────────────────────────────────────────────────

struct HealthCheckConfig {
    std::chrono::milliseconds interval{5'000};
    std::chrono::milliseconds timeout{2'000};
    std::uint32_t failure_threshold = 3;             // 连续失败 →不健康
    std::uint32_t recovery_threshold = 2;            // 连续成功 →健康
    std::chrono::milliseconds drain_timeout{30'000}; // 在排空状态的最大时间
};

// ── 集群路由器 ─────────────────────────────────────────────────────

class ClusterRouter {
  public:
    using HealthCheckFn = std::function<bool(const NodeId&)>;

    explicit ClusterRouter(HealthCheckConfig config = {});
    ~ClusterRouter();

    ClusterRouter(const ClusterRouter&) = delete;
    ClusterRouter& operator=(const ClusterRouter&) = delete;

    // ── 登记 ──────────────────────────────────────────────────

    /// 在集群中注册服务实例。
    void register_service(ServiceInstance instance);

    /// 取消服务实例的登记。
    void deregister_service(const std::string& service_name, const NodeId& node);

    // ── 发现 ─────────────────────────────────────────────────────

    /// 找一个健康的例子来做服务(圆形罗宾).
    [[nodiscard]] std::optional<ServiceInstance> discover(const std::string& service_name);

    /// 给所有健康的例子提供服务。
    [[nodiscard]] std::vector<ServiceInstance> discover_all(const std::string& service_name);

    /// 获取完整的路线表 (用于诊断).
    [[nodiscard]] std::unordered_map<std::string, RouteEntry> route_table() const;

    // ── 卫生 ────────────────────────────────────────────────────────

    /// 设置健康检查函数 (e.g., TCP连接到节点).
    void set_health_check(HealthCheckFn fn) {
        health_check_fn_ = std::move(fn);
    }

    /// 一个健康检查周期，应该定期调用。
    void run_health_checks();

    /// 标记服务实例为健康/不健康。
    void mark_healthy(const std::string& service_name, const NodeId& node);
    void mark_unhealthy(const std::string& service_name, const NodeId& node);

    // ── 排空 ──────────────────────────────────────────────────────

    /// 开始排泄一个节点 (停止路由新的请求，等待现有的).
    void start_drain(const std::string& service_name, const NodeId& node);

    // ── 远程路由 ────────────────────────────────────────────────

    /// 发送一个远程节点上的Actor 的消息。
    /// @param node_id  目标节点名称 (NodeId::node_name)
    /// @param actor_id 目标演员 ID作为十数字符串
    /// @param payload  信息内容
    /// @return true如果信息已被接受交付
    bool send_to(const std::string& node_id, const std::string& actor_id,
                 const std::string& payload);

    /// 设置本地节点 ID,以便路由器能
    /// 够区分本地与远程节点，以创建RemoteActorRef.
    void set_local_node_id(NodeId node);

    // ── 统计数据 ─────────────────────────────────────────────────────────

    [[nodiscard]] std::size_t total_services() const;
    [[nodiscard]] std::size_t healthy_count(const std::string& service_name) const;
    [[nodiscard]] std::size_t unhealthy_count(const std::string& service_name) const;

  private:
    ServiceInstance* find_instance(const std::string& service_name, const NodeId& node);

    HealthCheckConfig config_;
    HealthCheckFn health_check_fn_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, RouteEntry> routes_;
    std::unordered_map<std::string, std::uint32_t> failure_counts_;
    std::unordered_map<std::string, std::uint32_t> success_counts_;

    struct RemoteRoutingData;
    std::unique_ptr<RemoteRoutingData> remote_routing_;
    std::optional<NodeId> local_node_id_;
};

} // namespace v3::cluster
