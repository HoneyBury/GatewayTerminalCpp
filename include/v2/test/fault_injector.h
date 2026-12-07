// 故障注入器由测试夹具控制，用来观察延迟或不可用时上层如何恢复。
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace v2::test {

// ============================================================================
// LatencyInjector
//
// 在每次调用之前，将返回电话并注入可配置的延迟。
// 在 [min,max] 中支持固定延迟或均匀 随机延误。
// 完全安全。
// ============================================================================

class LatencyInjector {
  public:
    using Callback = std::function<void()>;

    /// 建设的延迟是固定的。
    LatencyInjector(Callback callback, std::chrono::milliseconds delay)
        : callback_(std::move(callback)), use_fixed_(true), fixed_delay_(delay), min_delay_(delay),
          max_delay_(delay), rng_(std::random_device{}()), delay_dist_(0, 0) {}

    /// 在 min_delay, max_delay 中，随机延迟均匀 的构建。
    LatencyInjector(Callback callback, std::chrono::milliseconds min_delay,
                    std::chrono::milliseconds max_delay)
        : callback_(std::move(callback)), use_fixed_(false), fixed_delay_(min_delay),
          min_delay_(min_delay), max_delay_(max_delay), rng_(std::random_device{}()),
          delay_dist_(static_cast<int>(min_delay.count()), static_cast<int>(max_delay.count())) {}

    /// 在设置延迟后调用回调。
    void operator()() {
        auto delay = compute_delay();
        std::this_thread::sleep_for(delay);
        callback_();
    }

    /// 设置固定延迟。
    void set_delay(std::chrono::milliseconds delay) {
        std::lock_guard<std::mutex> lock(mutex_);
        use_fixed_ = true;
        fixed_delay_ = delay;
        min_delay_ = delay;
        max_delay_ = delay;
        delay_dist_ = std::uniform_int_distribution<int>(0, 0);
    }

    /// 设置统一的随机延迟范围。
    void set_delay_range(std::chrono::milliseconds min_delay, std::chrono::milliseconds max_delay) {
        std::lock_guard<std::mutex> lock(mutex_);
        use_fixed_ = false;
        fixed_delay_ = min_delay;
        min_delay_ = min_delay;
        max_delay_ = max_delay;
        delay_dist_ = std::uniform_int_distribution<int>(static_cast<int>(min_delay.count()),
                                                         static_cast<int>(max_delay.count()));
    }

  private:
    std::chrono::milliseconds compute_delay() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (use_fixed_) {
            return fixed_delay_;
        }
        return std::chrono::milliseconds(delay_dist_(rng_));
    }

    Callback callback_;
    bool use_fixed_;
    std::chrono::milliseconds fixed_delay_;
    std::chrono::milliseconds min_delay_;
    std::chrono::milliseconds max_delay_;
    std::mt19937 rng_;
    std::uniform_int_distribution<int> delay_dist_;
    mutable std::mutex mutex_;
};

// ============================================================================
// FailureInjector
//
// 根据可配置的概率 (0.0 = 永远，
// 1.0 = 总是) 确定操作是否应
// 该失败.使用 std::mt19937用于随机数生成。
// ============================================================================

class FailureInjector {
  public:
    /// 用初始失败率构建。
    explicit FailureInjector(double rate = 0.0)
        : rate_(rate), rng_(std::random_device{}()), dist_(0.0, 1.0) {}

    /// 如果根据配置速度操作失败，返回 true.
    bool should_fail() {
        std::lock_guard<std::mutex> lock(mutex_);
        return dist_(rng_) < rate_;
    }

    /// 设置故障率 (0.0 至1.0).
    void set_rate(double rate) {
        std::lock_guard<std::mutex> lock(mutex_);
        rate_ = rate;
    }

    /// 获取目前的失败率。
    [[nodiscard]] double rate() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return rate_;
    }

  private:
    double rate_;
    std::mt19937 rng_;
    std::uniform_real_distribution<double> dist_;
    mutable std::mutex mutex_;
};

// ============================================================================
// NetworkPartitionSimulator
//
// 简易 TCP 数据中继，用于模拟网络分区。
// 可以在传输达到指定字节数后丢弃数据，
// 也可以按配置的概率随机丢弃数据。
//
// 通过简单的语法来将
// Boost.Asio类型隐藏于本标题的消费者。
// ============================================================================

class NetworkPartitionSimulator {
  public:
    /// 用继电器参数构建模拟器。
    /// @param listen_port  在当地的接听端口 (0 = OS -分配).
    /// @param target_host  在河流上，要传递给主机。
    /// @param target_port  在河流上端口进行传输。
    NetworkPartitionSimulator(uint16_t listen_port, const std::string& target_host,
                              uint16_t target_port);

    ~NetworkPartitionSimulator();

    /// 启动继电器，产生背景接收线。
    void start();

    /// 停止继电器，关闭所有连接，并加入背景线程。
    void stop();

    /// 在所有连接中传输 N 总字节后，
    /// 将所有数据丢弃.设置为 std::numeric_limits < size_t >::max() 禁用。
    void set_drop_after_bytes(size_t bytes);

    /// 随机降低数据以给定的速度 (0.0 至1.0).
    void set_drop_rate(double rate);

    /// 返回真实的听取端口 (当请求端口0 时有用).
    [[nodiscard]] uint16_t listen_port() const;

    /// 如果继电器目前运行，返回 true.
    [[nodiscard]] bool is_running() const;

    NetworkPartitionSimulator(const NetworkPartitionSimulator&) = delete;
    NetworkPartitionSimulator& operator=(const NetworkPartitionSimulator&) = delete;
    NetworkPartitionSimulator(NetworkPartitionSimulator&&) = delete;
    NetworkPartitionSimulator& operator=(NetworkPartitionSimulator&&) = delete;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::test
