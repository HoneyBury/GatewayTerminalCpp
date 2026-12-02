// 熔断后经过冷却才允许半开探测，探测结果决定恢复流量还是继续熔断。
#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>

namespace v2::service {

struct CircuitBreakerOptions {
    std::uint32_t failure_threshold = 3;
    std::chrono::milliseconds timeout{30'000};
    std::uint32_t half_open_max_requests = 1;
};

enum class CircuitBreakerState {
    kClosed,
    kOpen,
    kHalfOpen,
};

class CircuitBreaker {
  public:
    CircuitBreaker();
    explicit CircuitBreaker(CircuitBreakerOptions options);

    CircuitBreaker(const CircuitBreaker&) = delete;
    CircuitBreaker& operator=(const CircuitBreaker&) = delete;
    CircuitBreaker(CircuitBreaker&&) = delete;
    CircuitBreaker& operator=(CircuitBreaker&&) = delete;

    void on_success();
    void on_failure();

    [[nodiscard]] bool allow_request();
    [[nodiscard]] CircuitBreakerState state() const noexcept;
    [[nodiscard]] std::uint32_t failure_count() const noexcept;
    [[nodiscard]] std::uint32_t half_open_requests() const noexcept;

    void configure(CircuitBreakerOptions options);
    void reset();

  private:
    void transition_to(CircuitBreakerState new_state);
    [[nodiscard]] bool is_timeout_expired() const;

    mutable std::mutex mutex_;
    CircuitBreakerOptions options_;
    CircuitBreakerState state_{CircuitBreakerState::kClosed};
    std::uint32_t failure_count_{0};
    std::uint32_t half_open_requests_{0};
    std::chrono::steady_clock::time_point opened_at_;
};

} // namespace v2::service
