// 限流状态按会话或相应来源累计，时间配置用于暖机与登录失败后的冷却。
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace net {

struct RateLimitConfig {
    std::size_t max_per_second = 32;             // 通常的限流
    std::size_t warmup_max_per_second = 8;       // 在加热过程中降低限量
    std::chrono::seconds warmup_duration{10};    // 升级期
    std::size_t login_max_attempts = 5;          // 在封锁之前最大的登录失败
    std::chrono::seconds login_block_window{60}; // 过度故障后的区块持续时间
    std::size_t guest_max_per_second = 16;       // 客人价格限制
};

class RateLimiter {
  public:
    explicit RateLimiter(RateLimitConfig config = {}) : config_(config) {}

    // 检查连接是否允许发送消息。
    // 返回true如果在限度范围内，false如果有限流。
    bool check_connection(std::uint64_t session_id, std::chrono::steady_clock::duration age,
                          bool is_guest = false) {
        const auto now = std::chrono::steady_clock::now();
        std::scoped_lock lock(mutex_);

        auto& state = connection_states_[session_id];
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::seconds>(now - state.window_start);

        // 如果过期，重新设置窗口
        if (elapsed >= std::chrono::seconds(1)) {
            state.window_start = now;
            state.count = 0;
        }

        // 根据热身和客户身份计算有效限额
        std::size_t limit = config_.max_per_second;
        if (is_guest) {
            limit = config_.guest_max_per_second;
        } else if (age < config_.warmup_duration) {
            // 从 warmup_max到高于 warmup_duration的线性坡道
            const auto age_sec = std::chrono::duration_cast<std::chrono::seconds>(age).count();
            const auto warmup_sec = config_.warmup_duration.count();
            limit = config_.warmup_max_per_second +
                    (config_.max_per_second - config_.warmup_max_per_second) * age_sec / warmup_sec;
        }

        if (state.count >= limit)
            return false;
        ++state.count;
        return true;
    }

    // 每用户检查率 (共享所有相同用户的连接)
    bool check_user(const std::string& user_id) {
        const auto now = std::chrono::steady_clock::now();
        std::scoped_lock lock(mutex_);

        auto& state = user_states_[user_id];
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::seconds>(now - state.window_start);

        if (elapsed >= std::chrono::seconds(1)) {
            state.window_start = now;
            state.count = 0;
        }

        // 每个用户的限制是每连接的限度 (多个标签等)
        const std::size_t limit = config_.max_per_second * 2;
        if (state.count >= limit)
            return false;
        ++state.count;
        return true;
    }

    // 追踪登录尝试。 true 如果允许， false 如果被封锁。
    bool check_login_attempt(const std::string& ip, const std::string& user_id) {
        const auto now = std::chrono::steady_clock::now();
        std::scoped_lock lock(mutex_);

        // 检查IP区块
        auto& ip_state = login_ip_states_[ip];
        if (ip_state.blocked_until > now)
            return false;
        if (std::chrono::duration_cast<std::chrono::seconds>(now - ip_state.window_start) >=
            config_.login_block_window) {
            ip_state.window_start = now;
            ip_state.failures = 0;
        }

        // 每个用户的区块检查
        auto& user_state = login_user_states_[user_id];
        if (user_state.blocked_until > now)
            return false;
        if (std::chrono::duration_cast<std::chrono::seconds>(now - user_state.window_start) >=
            config_.login_block_window) {
            user_state.window_start = now;
            user_state.failures = 0;
        }

        return true;
    }

    // 记录未能登录尝试
    void record_login_failure(const std::string& ip, const std::string& user_id) {
        const auto now = std::chrono::steady_clock::now();
        std::scoped_lock lock(mutex_);

        auto& ip_state = login_ip_states_[ip];
        ip_state.failures++;
        if (ip_state.failures >= config_.login_max_attempts) {
            ip_state.blocked_until = now + config_.login_block_window;
        }

        auto& user_state = login_user_states_[user_id];
        user_state.failures++;
        if (user_state.failures >= config_.login_max_attempts) {
            user_state.blocked_until = now + config_.login_block_window;
        }
    }

    void cleanup_session(std::uint64_t session_id) {
        std::scoped_lock lock(mutex_);
        connection_states_.erase(session_id);
    }

  private:
    struct WindowState {
        std::chrono::steady_clock::time_point window_start{};
        std::size_t count = 0;
    };

    struct LoginState {
        std::chrono::steady_clock::time_point window_start{};
        std::chrono::steady_clock::time_point blocked_until{};
        std::size_t failures = 0;
    };

    // 检查每条消息类型的限流. 如果允许，返回true.
    bool check_message_type(std::uint64_t session_id, std::uint16_t message_id,
                            std::chrono::steady_clock::duration age) {
        // 系统消息(kicks, 错误) 绕行限流
        if (is_system_message(message_id))
            return true;

        std::size_t limit = config_.max_per_second;
        if (is_login_message(message_id))
            limit = std::min<std::size_t>(5, limit);
        else if (is_battle_message(message_id))
            limit = std::max<std::size_t>(limit, 100);

        return check_connection(session_id, age) && check_message_window(session_id, limit);
    }

  private:
    static bool is_system_message(std::uint16_t msg_id) {
        return msg_id >= 1003 && msg_id <= 1004; // 示例：kSessionKickedPush, kSessionResumedPush
    }

    static bool is_login_message(std::uint16_t msg_id) {
        return msg_id >= 2001 && msg_id <= 2002;
    }

    static bool is_battle_message(std::uint16_t msg_id) {
        return msg_id >= 4001 && msg_id <= 4006;
    }

    bool check_message_window(std::uint64_t session_id, std::size_t limit) {
        const auto now = std::chrono::steady_clock::now();
        auto& state = msg_type_states_[session_id];
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::seconds>(now - state.window_start);
        if (elapsed >= std::chrono::seconds(1)) {
            state.window_start = now;
            state.count = 0;
        }
        if (state.count >= limit)
            return false;
        ++state.count;
        return true;
    }

    RateLimitConfig config_;
    std::mutex mutex_;
    std::unordered_map<std::uint64_t, WindowState> connection_states_;
    std::unordered_map<std::uint64_t, WindowState> msg_type_states_;
    std::unordered_map<std::string, WindowState> user_states_;
    std::unordered_map<std::string, LoginState> login_ip_states_;
    std::unordered_map<std::string, LoginState> login_user_states_;
};

} // namespace net
