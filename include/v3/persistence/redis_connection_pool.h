// 借用句柄析构时归还连接，使用者可以将整个操作限制在一次借用内。
#pragma once
// 3.2.0: Redis多线接入连接池。
// 提供RAII连接借款自动回报。

#include "v3/persistence/redis_client.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace v3::persistence {

class RedisConnectionPool;

class PooledConnection {
  public:
    PooledConnection() = default;
    ~PooledConnection();

    PooledConnection(const PooledConnection&) = delete;
    PooledConnection& operator=(const PooledConnection&) = delete;
    PooledConnection(PooledConnection&& other) noexcept;
    PooledConnection& operator=(PooledConnection&& other) noexcept;

    RedisClient* operator->() {
        return client_;
    }
    RedisClient& operator*() {
        return *client_;
    }
    [[nodiscard]] RedisClient* get() const {
        return client_;
    }
    [[nodiscard]] explicit operator bool() const {
        return client_ != nullptr;
    }

  private:
    friend class RedisConnectionPool;
    PooledConnection(RedisClient* client, RedisConnectionPool* pool);
    void release();

    RedisClient* client_ = nullptr;
    RedisConnectionPool* pool_ = nullptr;
};

class RedisConnectionPool {
  public:
    struct Config {
        RedisClient::Config redis;
        std::size_t max_size = 4;
        std::chrono::milliseconds idle_timeout{60'000};
        std::chrono::milliseconds acquire_timeout{5'000};
    };

    explicit RedisConnectionPool(Config config);
    ~RedisConnectionPool();

    RedisConnectionPool(const RedisConnectionPool&) = delete;
    RedisConnectionPool& operator=(const RedisConnectionPool&) = delete;
    RedisConnectionPool(RedisConnectionPool&&) = delete;
    RedisConnectionPool& operator=(RedisConnectionPool&&) = delete;

    /// 如果游泳池耗尽，就能连接到 acquire_timeout.
    /// 在截止时间时返回空置 PooledConnection 或如果没有可达的 Redis.
    [[nodiscard]] PooledConnection acquire();

    /// 如果没有连接，即时返回 nullptr.
    [[nodiscard]] PooledConnection try_acquire();

    [[nodiscard]] std::size_t size() const;
    [[nodiscard]] std::size_t idle_count() const;

  private:
    friend class PooledConnection;
    void release(RedisClient* client);

    struct Slot {
        std::unique_ptr<RedisClient> client;
        bool in_use = false;
    };

    Config config_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Slot> slots_;
};

} // namespace v3::persistence
