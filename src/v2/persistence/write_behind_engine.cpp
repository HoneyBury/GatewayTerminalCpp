// 工作线程处理队列、失败重试和 flush 条件，避免写盘等待占据业务路径。
#include "v2/persistence/write_behind_engine.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace v2::persistence {

// -----------------------------------------------------------------------
// 建设/破坏
// -----------------------------------------------------------------------

WriteBehindEngine::WriteBehindEngine(Options opts) : opts_(std::move(opts)) {
    worker_ = std::thread(&WriteBehindEngine::worker_loop, this);
}

WriteBehindEngine::WriteBehindEngine() : WriteBehindEngine(Options{}) {}

WriteBehindEngine::~WriteBehindEngine() {
    // 尽量把剩下的工作耗尽以慷慨的超时。
    drain(std::chrono::seconds(5));
    running_ = false;
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

// -----------------------------------------------------------------------
// 推进
// -----------------------------------------------------------------------

bool WriteBehindEngine::try_push(std::function<bool()> task) {
    if (!task)
        return false;

    std::lock_guard lock(mutex_);
    if (queue_.size() >= opts_.max_queue_size) {
        return false; // 逆压力
    }

    const auto now = std::chrono::steady_clock::now();
    queue_.push_back(TaskEntry{
        .task = std::move(task),
        .retries_left = opts_.max_retries,
        .ready_at = now,
        .enqueued_at = now,
    });
    cv_.notify_one();
    return true;
}

void WriteBehindEngine::push(std::function<bool()> task) {
    // 旋转的试帧推进 率很短，这使得API保持简单
    // 在没有引入外部同步原始的。
    while (!try_push(std::move(task))) {
        std::this_thread::yield();
    }
}

// -----------------------------------------------------------------------
// 生命周期
// -----------------------------------------------------------------------

void WriteBehindEngine::flush() {
    std::unique_lock lock(mutex_);
    // 队列为空时仍可能有写入在执行。工作线程也空闲后才能结束 flush。
    cv_.wait(lock, [this] { return queue_.empty() && worker_idle_; });
}

std::uint64_t WriteBehindEngine::drain(std::chrono::milliseconds timeout) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    std::unique_lock lock(mutex_);

    // 等待工人完成任何工作，直到最后期限。
    cv_.wait_until(lock, deadline, [this] { return queue_.empty() && worker_idle_; });

    // 扔掉剩下的东西。
    const std::uint64_t dropped = queue_.size();
    if (dropped > 0) {
        dropped_count_ += dropped;
        queue_.clear();
        spdlog::warn("[WriteBehindEngine] drain timeout -- discarded {} pending tasks", dropped);
    }
    return dropped;
}

// -----------------------------------------------------------------------
// 内部观察
// -----------------------------------------------------------------------

WriteBehindMetrics WriteBehindEngine::get_metrics() const {
    std::lock_guard lock(mutex_);
    WriteBehindMetrics m;
    m.pending_count = queue_.size();
    m.dropped_count = dropped_count_;
    m.retry_count = retry_count_;
    m.success_count = success_count_;
    m.fail_count = fail_count_;
    m.degraded = degraded_;
    if (latency_samples_ > 0) {
        m.avg_latency_ms = std::chrono::duration<double, std::milli>(total_latency_).count() /
                           static_cast<double>(latency_samples_);
    }
    return m;
}

// -----------------------------------------------------------------------
// 工人
// -----------------------------------------------------------------------

std::chrono::milliseconds WriteBehindEngine::retry_delay(int attempt) const {
    // 指数值：基 * 2^尝试，限于 max_retry_delay.
    auto d = opts_.base_retry_delay;
    for (int i = 0; i < attempt; ++i) {
        d *= 2;
        if (d >= opts_.max_retry_delay)
            return opts_.max_retry_delay;
    }
    return d;
}

void WriteBehindEngine::worker_loop() {
    while (running_) {
        TaskEntry entry;
        {
            std::unique_lock lock(mutex_);

            // 等到有准备完成任务。
            cv_.wait(lock, [this] {
                if (!running_)
                    return true;
                if (queue_.empty())
                    return false;
                return queue_.front().ready_at <= std::chrono::steady_clock::now();
            });

            if (!running_ && queue_.empty()) {
                return;
            }
            if (queue_.empty()) {
                continue; // 虚假的唤醒
            }

            // 检查前面的任务是否实际上准备好 (应该是，
            // 但时钟取整可能产生边界情况）。
            const auto now = std::chrono::steady_clock::now();
            if (queue_.front().ready_at > now) {
                // 在完成任务之前睡觉，然后再尝试。
                cv_.wait_for(lock, queue_.front().ready_at - now);
                continue;
            }

            worker_idle_ = false;
            entry = std::move(queue_.front());
            queue_.pop_front();
        }

        // --- 执行 (锁外) ------------------------------------
        const auto exec_start = std::chrono::steady_clock::now();
        const bool ok = entry.task ? entry.task() : false;
        const auto exec_elapsed = std::chrono::steady_clock::now() - exec_start;

        {
            std::lock_guard lock(mutex_);

            if (ok) {
                ++success_count_;
                total_latency_ += exec_elapsed;
                ++latency_samples_;
            } else if (entry.retries_left > 0) {
                // 设定一个重复试验。
                const int attempt = opts_.max_retries - entry.retries_left;
                const auto delay = retry_delay(attempt);
                const auto ready_at = std::chrono::steady_clock::now() + delay;

                queue_.push_back(TaskEntry{
                    .task = std::move(entry.task),
                    .retries_left = entry.retries_left - 1,
                    .ready_at = ready_at,
                    .enqueued_at = entry.enqueued_at,
                });
                ++retry_count_;
                spdlog::warn("[WriteBehindEngine] task failed, retry {}/{} in {}ms", attempt + 1,
                             opts_.max_retries, delay.count());
            } else {
                // 没有再尝试，放弃任务并进入降级模式。
                ++dropped_count_;
                degraded_ = true;
                spdlog::error("[WriteBehindEngine] task dropped after {} retries -- "
                              "entering degraded mode",
                              opts_.max_retries);
            }

            worker_idle_ = true;

            // 排队已经耗尽了足够的时，退出降级模式。
            if (degraded_ && queue_.size() < opts_.degradation_threshold) {
                degraded_ = false;
                spdlog::info("[WriteBehindEngine] queue drained, exiting degraded mode");
            }
        }
        cv_.notify_all();
    }
}

} // namespace v2::persistence
