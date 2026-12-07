// 各级令牌桶一起限制入口流量，返回结果可包含建议的重试等待时间。
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "v2/gateway/gateway_actor_messages.h"

namespace v2::gateway {

// ---------------------------------------------------------------------------
// RateLimitResult — 每一次限流检查返回
// ---------------------------------------------------------------------------
struct RateLimitResult {
    bool allowed = true;
    std::string reason;
    int retry_after_ms = 0;
};

// ---------------------------------------------------------------------------
// TokenBucket — 令牌桶算法，以时间为基础的填充
// ---------------------------------------------------------------------------
struct TokenBucket {
    double capacity = 100.0;
    double refill_rate = 10.0; // 每秒的代币
    double current = 100.0;
    std::chrono::steady_clock::time_point last_refill = std::chrono::steady_clock::now();

    TokenBucket() = default;

    TokenBucket(double cap, double rate)
        : capacity(cap), refill_rate(rate), current(cap),
          last_refill(std::chrono::steady_clock::now()) {}

    // 基于过去的时间，永远不会超过容量。
    void refill() {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = now - last_refill;
        if (elapsed > std::chrono::seconds(0)) {
            const double seconds = std::chrono::duration<double>(elapsed).count();
            current = std::min(capacity, current + seconds * refill_rate);
            last_refill = now;
        }
    }

    // 消费 `count` 代币，回报 true 如果有足够的代币。
    bool try_consume(double count = 1.0) {
        refill();
        if (current >= count) {
            current -= count;
            return true;
        }
        return false;
    }

    // 估计到单个代币可用之前有多少毫秒。
    int estimate_retry_ms() const {
        if (current >= 1.0)
            return 0;
        const double deficit = 1.0 - current;
        const int ms = static_cast<int>(std::ceil(deficit / refill_rate * 1000.0));
        return std::max(1, ms);
    }
};

// ---------------------------------------------------------------------------
// RateLimiter — 多级限流器
//
// 检查应按照下列顺序进行：
//   1.每连接 (session_id)
//   2.全球每条消息类型
//   3. per- IP (当ip_hint不空时)
//   4.每用户 (当user_id不空时)
//   5. 登录特定 (当protocol_message_id == 2001)
// ---------------------------------------------------------------------------
class RateLimiter {
  public:
    struct Config {
        double connection_limit = 100.0;   // 每个连接的代币/秒
        double message_type_limit = 500.0; // 每个协议消息类型的代币/s
        double ip_limit = 200.0;           // 每个 IP 的代币/秒
        double user_limit = 50.0;          // 每个用户的代币/秒
        double login_limit = 5.0;          // 全球登录代币
    };

    RateLimiter() : config_{} {}
    explicit RateLimiter(Config config)
        : config_(std::move(config)), login_bucket_(config_.login_limit, config_.login_limit) {}

    using Clock = std::chrono::steady_clock;
    static constexpr auto kIdleRetention = std::chrono::seconds(30);

    void close_session(SessionId session_id) {
        std::scoped_lock lock(mutex_);
        connection_buckets_.erase(session_id);
    }

    void prune_idle(Clock::time_point now = Clock::now()) {
        std::scoped_lock lock(mutex_);
        prune_idle_locked(now);
    }

    struct Counts {
        std::size_t connections;
        std::size_t users;
    };

    [[nodiscard]] Counts counts() const {
        std::scoped_lock lock(mutex_);
        return {connection_buckets_.size(), user_buckets_.size()};
    }

    // 检查`envelope`所描述的请求是否允许。
    // `session_id`标识TCP/WS连接。
    // `ip_hint`是远程地址 (可能是空的).
    // `user_id`是身份验证的用户 (可能为前作者 MSG 空).
    RateLimitResult check(const ClientEnvelope& envelope, SessionId session_id,
                          const std::string& ip_hint = {}, const std::string& user_id = {}) {
        std::scoped_lock lock(mutex_);
        prune_idle_locked(Clock::now());

        // 1.每连接
        auto& conn_bucket =
            get_or_create(connection_buckets_, session_id, config_.connection_limit);
        if (!conn_bucket.try_consume()) {
            return {false, "connection_rate_limited", conn_bucket.estimate_retry_ms()};
        }

        // 2. 全球每条消息类型
        auto& msg_bucket = get_or_create(msg_type_buckets_, envelope.protocol_message_id,
                                         config_.message_type_limit);
        if (!msg_bucket.try_consume()) {
            return {false, "message_type_rate_limited", msg_bucket.estimate_retry_ms()};
        }

        // 3. 每个 IP
        if (!ip_hint.empty()) {
            auto& ip_bucket = get_or_create(ip_buckets_, ip_hint, config_.ip_limit);
            if (!ip_bucket.try_consume()) {
                return {false, "ip_rate_limited", ip_bucket.estimate_retry_ms()};
            }
        }

        // 4. 每个用户
        if (!user_id.empty()) {
            auto& user_bucket = get_or_create(user_buckets_, user_id, config_.user_limit);
            if (!user_bucket.try_consume()) {
                return {false, "user_rate_limited", user_bucket.estimate_retry_ms()};
            }
        }

        // 5. 登录特定的攻击性限制
        if (envelope.protocol_message_id == 2001) { // kLoginRequest
            if (!login_bucket_.try_consume()) {
                return {false, "login_rate_limited", login_bucket_.estimate_retry_ms()};
            }
        }

        return {true, "", 0};
    }

  private:
    void prune_idle_locked(Clock::time_point now) {
        if (now < next_prune_at_)
            return;
        next_prune_at_ = now + kIdleRetention;
        // 只回收已可完全补满的桶，短时间断开重连仍沿用同一用户的令牌余额。
        const auto idle_and_full = [now](const auto& item) {
            const auto& bucket = item.second;
            const auto idle = now - bucket.last_refill;
            return idle >= kIdleRetention &&
                   bucket.current +
                           std::chrono::duration<double>(idle).count() * bucket.refill_rate >=
                       bucket.capacity;
        };
        std::erase_if(user_buckets_, idle_and_full);
        std::erase_if(ip_buckets_, idle_and_full);
    }

    // 获取或创建辅助器：返回`key`的桶引用，
    // 如果它还不存在，将其初始化为 `limit`代币。
    template <typename Key>
    static TokenBucket& get_or_create(std::unordered_map<Key, TokenBucket>& map, const Key& key,
                                      double limit) {
        auto [it, created] = map.try_emplace(key, limit, limit);
        return it->second;
    }

    Config config_;
    TokenBucket login_bucket_;
    mutable std::mutex mutex_;
    Clock::time_point next_prune_at_{};
    std::unordered_map<SessionId, TokenBucket> connection_buckets_;
    std::unordered_map<std::string, TokenBucket> ip_buckets_;
    std::unordered_map<std::string, TokenBucket> user_buckets_;
    std::unordered_map<std::uint16_t, TokenBucket> msg_type_buckets_;
};

} // namespace v2::gateway
