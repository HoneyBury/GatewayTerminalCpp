// 有序集合维护分数和排名，显示名及幂等标记由对应哈希表保存。
#pragma once
// Redis -支持的排行榜使用ZSET操作。
// 在 LeaderboardService 中的内存 SortedSet 倒置替换。

#include "v3/persistence/redis_client.h"
#include "v3/persistence/redis_connection_pool.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace v3::persistence {

struct LeaderboardEntry {
    std::string user_id;
    std::string display_name;
    std::int64_t score = 0;
    std::int64_t rank = 0; // 基于1
};

class RedisLeaderboard {
  public:
    struct Config {
        RedisClient::Config redis;
        std::string key = "lb:default"; // Redis ZSET键
        std::size_t pool_size = 0;      // 0 =使用直接连接 (遗产)
        std::chrono::milliseconds acquire_timeout_ms{5000};
    };

    explicit RedisLeaderboard(Config config);
    RedisLeaderboard(Config config, std::shared_ptr<RedisConnectionPool> pool);
    ~RedisLeaderboard();

    RedisLeaderboard(const RedisLeaderboard&) = delete;
    RedisLeaderboard& operator=(const RedisLeaderboard&) = delete;
    RedisLeaderboard(RedisLeaderboard&&) noexcept;
    RedisLeaderboard& operator=(RedisLeaderboard&&) noexcept;

    /// 提交或更新一个分数. 返回新的排名 (基于1).
    std::optional<std::int64_t> submit(const std::string& user_id, const std::string& display_name,
                                       std::int64_t score);

    std::optional<RedisClient::ScoreWrite>
    submit_once(const std::string& user_id, const std::string& display_name, std::int64_t score,
                const std::string& settlement_id, bool keep_highest = false,
                const std::string& event_prefix = {});

    /// 根据分数 (下降) 的前 K 入口。
    std::vector<LeaderboardEntry> top_k(std::size_t k);

    /// 查看用户的排名和分数。
    std::optional<LeaderboardEntry> rank_of(const std::string& user_id);

    /// 排行榜中的入口数量。
    std::size_t size();

    /// Redis是否可用。
    [[nodiscard]] bool available() const;

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v3::persistence
