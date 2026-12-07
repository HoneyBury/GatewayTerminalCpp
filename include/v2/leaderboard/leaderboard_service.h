// 排行榜同时支持内存、单机 Redis 和 Raft。启动前的配置决定后端采用的存储路径。
#pragma once
// G2:内存排序设置领先表服务。
// 3.2.0:可选的 Redis后端通过 set_redis_leaderboard ().

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "v3/cluster/tls_config.h"

namespace v3::cluster {
struct RaftConfig;
}

namespace v3::persistence {
class RedisLeaderboard;
class RedisEventStore;
} // namespace v3::persistence

namespace v2::leaderboard {

struct LeaderboardEntry {
    std::string user_id;
    std::string display_name;
    std::int64_t score = 0;
    std::int64_t rank = 0; // 基于1 的等级
};

class LeaderboardService {
  public:
    explicit LeaderboardService(std::uint16_t port);
    ~LeaderboardService();

    void start();
    void stop();
    [[nodiscard]] std::uint16_t local_port() const;

    // 设置Redis支持的排行榜. 如果不设置，则返回内存。
    void set_redis_leaderboard(std::shared_ptr<v3::persistence::RedisLeaderboard> redis_lb);

    // 3.5.0:设置Redis - 支持的事件存储器为分数事件.可选。
    void set_redis_event_store(std::shared_ptr<v3::persistence::RedisEventStore> event_store);

    // V3.4.0:单机/领先部署的可选 Raft配置。
    void set_raft_config(v3::cluster::RaftConfig config);
    [[nodiscard]] bool is_raft_leader() const;
    void set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config);

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::leaderboard
