// 池管理借出、归还与可用性，调用方用持有期限制连接的独占范围。
// Redis连接池的实现。

#include "v3/persistence/redis_connection_pool.h"

#include <utility>

namespace v3::persistence {

// ── PooledConnection ──────────────────────────────────────────────────

PooledConnection::PooledConnection(RedisClient* client, RedisConnectionPool* pool)
    : client_(client), pool_(pool) {}

PooledConnection::~PooledConnection() {
    release();
}

PooledConnection::PooledConnection(PooledConnection&& other) noexcept
    : client_(std::exchange(other.client_, nullptr)), pool_(std::exchange(other.pool_, nullptr)) {}

PooledConnection& PooledConnection::operator=(PooledConnection&& other) noexcept {
    if (this != &other) {
        release();
        client_ = std::exchange(other.client_, nullptr);
        pool_ = std::exchange(other.pool_, nullptr);
    }
    return *this;
}

void PooledConnection::release() {
    if (client_ && pool_) {
        pool_->release(client_);
        client_ = nullptr;
        pool_ = nullptr;
    }
}

// ── RedisConnectionPool ───────────────────────────────────────────────

RedisConnectionPool::RedisConnectionPool(Config config) : config_(std::move(config)) {}

RedisConnectionPool::~RedisConnectionPool() {
    // PooledConnections必须在游泳池之前被摧毁。
}

PooledConnection RedisConnectionPool::acquire() {
    std::unique_lock lock(mutex_);
    auto deadline = std::chrono::steady_clock::now() + config_.acquire_timeout;

    while (true) {
        // 1.试用现有无效连接。
        for (auto& slot : slots_) {
            if (slot.in_use)
                continue;
            if (!slot.client->is_connected()) {
                // 死亡的连接，试着恢复。
                if (!slot.client->reconnect())
                    continue;
            }
            slot.in_use = true;
            return {slot.client.get(), this};
        }

        // 2. 创建新连接，如果最大。
        if (slots_.size() < config_.max_size) {
            auto client = std::make_unique<RedisClient>(config_.redis);
            if (client->reconnect()) {
                auto* ptr = client.get();
                slots_.push_back({std::move(client), true});
                return {ptr, this};
            }
        }

        // 3. 等待连接返回。
        if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
            return {};
        }
    }
}

PooledConnection RedisConnectionPool::try_acquire() {
    std::lock_guard lock(mutex_);

    // 1.试用现有无效连接。
    for (auto& slot : slots_) {
        if (slot.in_use)
            continue;
        if (!slot.client->is_connected()) {
            if (!slot.client->reconnect())
                continue;
        }
        slot.in_use = true;
        return {slot.client.get(), this};
    }

    // 2. 创建新连接，如果最大。
    if (slots_.size() < config_.max_size) {
        auto client = std::make_unique<RedisClient>(config_.redis);
        if (client->reconnect()) {
            auto* ptr = client.get();
            slots_.push_back({std::move(client), true});
            return {ptr, this};
        }
    }

    // 3. 游泳池是完整的，没有闲置的连接。
    return {};
}

void RedisConnectionPool::release(RedisClient* client) {
    std::lock_guard lock(mutex_);
    for (auto& slot : slots_) {
        if (slot.client.get() == client) {
            slot.in_use = false;
            break;
        }
    }
    cv_.notify_one();
}

std::size_t RedisConnectionPool::size() const {
    std::lock_guard lock(mutex_);
    return slots_.size();
}

std::size_t RedisConnectionPool::idle_count() const {
    std::lock_guard lock(mutex_);
    std::size_t n = 0;
    for (const auto& s : slots_) {
        if (!s.in_use)
            ++n;
    }
    return n;
}

} // namespace v3::persistence
