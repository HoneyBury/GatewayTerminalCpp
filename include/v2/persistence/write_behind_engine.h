// 写入队列用退避处理暂时失败。调用方可通过指标和 flush 观察待完成工作。
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace v2::persistence {

/// 发动机健康和吞吐量。
struct WriteBehindMetrics {
    std::uint64_t pending_count = 0; ///< 目前排队中的任务
    std::uint64_t dropped_count = 0; ///由于重新尝试的疲劳，任务下降
    std::uint64_t retry_count = 0;   ///< 完成的全部重试尝试
    std::uint64_t success_count = 0; ///任务成功完成
    std::uint64_t fail_count = 0;    ///最终失败的任务
    double avg_latency_ms = 0.0;     ///< 每个任务的平均执行延迟
    bool degraded = false;           ///< 发动机处于优雅降解模式
};

/// 一台通用写回发动机，
/// 具有指数级反弹试验，背压信号，
/// 优雅的降解和排空时间关闭路径。
///
/// 线程安全：可以从任何线程调用所有公共方法。
class WriteBehindEngine {
  public:
    struct Options {
        /// 在 try_push () 拒绝新工作之前的最大队列深度。
        std::size_t max_queue_size = 10000;

        /// 排队深度会触发优雅降级模式。
        std::size_t degradation_threshold = 5000;

        /// 初始重试延迟 (每次失败后增加一倍).
        std::chrono::milliseconds base_retry_delay{100};

        /// 试验延误的上限。
        std::chrono::milliseconds max_retry_delay{5000};

        /// 在任务被丢弃之前，每项任务进行最大重试。
        int max_retries = 3;
    };

    explicit WriteBehindEngine(Options opts);
    WriteBehindEngine();
    ~WriteBehindEngine();

    // -- 推进 ----------------------------------------------------------------

    /// 试图排列一个任务. 当队列达到容量时返回
    /// false;调用者应该降低自己的行为。
    bool try_push(std::function<bool()> task);

    /// 排队在容量时，阻止任务。
    void push(std::function<bool()> task);

    // -- 生命周期 -----------------------------------------------------------

    /// 阻止到所有排队任务都完成了处理
    /// (或已经耗尽了重复尝试，然后被放弃).
    void flush();

    /// 等到 @p 截止时间完成，
    /// 然后丢弃剩余任务.返回丢弃的任务数量。
    std::uint64_t drain(std::chrono::milliseconds timeout);

    // -- 内部观察 -------------------------------------------------------

    /// 内部指标的原子快照。
    WriteBehindMetrics get_metrics() const;

  private:
    struct TaskEntry {
        std::function<bool()> task;
        int retries_left;
        std::chrono::steady_clock::time_point ready_at;
        std::chrono::steady_clock::time_point enqueued_at;
    };

    void worker_loop();
    std::chrono::milliseconds retry_delay(int attempt) const;

    Options opts_;

    std::deque<TaskEntry> queue_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    std::atomic<bool> running_{true};

    // 参数 (访问 mutex_)
    std::uint64_t dropped_count_ = 0;
    std::uint64_t retry_count_ = 0;
    std::uint64_t success_count_ = 0;
    std::uint64_t fail_count_ = 0;
    std::chrono::steady_clock::duration total_latency_{0};
    std::uint64_t latency_samples_ = 0;
    bool degraded_ = false;
    bool worker_idle_ = true;
};

} // namespace v2::persistence
