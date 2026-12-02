// 查询与提交都通过统一的连接获取入口，可选择直连或连接池。
// v3.2.0: Redis-backed leaderboard implementation.
// Uses Redis ZSET for scores and a hash for display names.
// v3.4.0: Supports RedisConnectionPool for multi-threaded access.

#include "v3/persistence/redis_leaderboard.h"

#include <algorithm>
#include <mutex>
#include <utility>

namespace v3::persistence {

class RedisLeaderboard::Impl {
  public:
    Impl(Config config, std::shared_ptr<RedisConnectionPool> pool = nullptr)
        : pool_(std::move(pool)), zset_key_(std::move(config.key)),
          names_key_(zset_key_ + ":names") {
        if (!pool_) {
            direct_client_ = std::make_unique<RedisClient>(std::move(config.redis));
        }
    }

    std::optional<RedisClient::ScoreWrite>
    submit_once(const std::string& user_id, const std::string& display_name, std::int64_t score,
                const std::string& settlement_id, bool keep_highest,
                const std::string& event_prefix) {
        return with_client([&](RedisClient& client) {
            return client.write_score(zset_key_, user_id, display_name, score, settlement_id,
                                      keep_highest, event_prefix);
        });
    }

    std::vector<LeaderboardEntry> top_k(std::size_t k) {
        return with_client([&](RedisClient& client) {
            std::vector<LeaderboardEntry> result;
            if (k == 0)
                return result;
            auto pairs =
                client.zrevrange_with_scores(zset_key_, 0, static_cast<std::int64_t>(k) - 1);
            result.reserve(pairs.size());
            std::int64_t rank = 1;
            for (auto& [user_id, score] : pairs) {
                auto name = client.hget(names_key_, user_id);
                result.push_back({.user_id = std::move(user_id),
                                  .display_name = name.value_or(""),
                                  .score = static_cast<std::int64_t>(score),
                                  .rank = rank++});
            }
            return result;
        });
    }

    std::optional<LeaderboardEntry> rank_of(const std::string& user_id) {
        return with_client([&](RedisClient& client) -> std::optional<LeaderboardEntry> {
            auto rank = client.zrevrank(zset_key_, user_id);
            if (!rank)
                return std::nullopt;
            auto score = client.zscore(zset_key_, user_id);
            if (!score)
                return std::nullopt;
            return LeaderboardEntry{.user_id = user_id,
                                    .display_name = client.hget(names_key_, user_id).value_or(""),
                                    .score = static_cast<std::int64_t>(*score),
                                    .rank = *rank + 1};
        });
    }

    std::size_t size() {
        return with_client([&](RedisClient& client) {
            return static_cast<std::size_t>(std::max<std::int64_t>(0, client.zcard(zset_key_)));
        });
    }

    bool available() {
        return with_client([](RedisClient&) { return true; });
    }

  private:
    template <class Operation>
    auto with_client(Operation operation) -> decltype(operation(std::declval<RedisClient&>())) {
        if (pool_) {
            auto lease = pool_->try_acquire();
            return lease ? operation(*lease) : decltype(operation(*lease)){};
        }
        std::lock_guard lock(direct_mutex_);
        if (direct_client_->is_connected() || direct_client_->reconnect())
            return operation(*direct_client_);
        return {};
    }

    std::shared_ptr<RedisConnectionPool> pool_;
    std::unique_ptr<RedisClient> direct_client_;
    std::mutex direct_mutex_;
    std::string zset_key_;
    std::string names_key_;
};

RedisLeaderboard::RedisLeaderboard(Config config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

RedisLeaderboard::RedisLeaderboard(Config config, std::shared_ptr<RedisConnectionPool> pool)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(pool))) {}

RedisLeaderboard::~RedisLeaderboard() = default;
RedisLeaderboard::RedisLeaderboard(RedisLeaderboard&&) noexcept = default;
RedisLeaderboard& RedisLeaderboard::operator=(RedisLeaderboard&&) noexcept = default;

std::optional<std::int64_t> RedisLeaderboard::submit(const std::string& user_id,
                                                     const std::string& display_name,
                                                     std::int64_t score) {
    auto result = submit_once(user_id, display_name, score, "");
    return result ? result->rank : std::nullopt;
}

std::optional<RedisClient::ScoreWrite>
RedisLeaderboard::submit_once(const std::string& user_id, const std::string& display_name,
                              std::int64_t score, const std::string& settlement_id,
                              bool keep_highest, const std::string& event_prefix) {
    return impl_->submit_once(user_id, display_name, score, settlement_id, keep_highest,
                              event_prefix);
}

std::vector<LeaderboardEntry> RedisLeaderboard::top_k(std::size_t k) {
    return impl_->top_k(k);
}

std::optional<LeaderboardEntry> RedisLeaderboard::rank_of(const std::string& user_id) {
    return impl_->rank_of(user_id);
}

std::size_t RedisLeaderboard::size() {
    return impl_->size();
}
bool RedisLeaderboard::available() const {
    return impl_->available();
}

} // namespace v3::persistence
