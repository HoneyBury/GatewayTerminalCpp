// 冷热路径宏由编译器决定是否采用，可在不支持相应属性的环境中退化使用。
#pragma once

#include "v2/memory/cache_line.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

// ============================================================================
// 热/冷路径径注释
//
// BOOST_HOT_PATH — 在热执行路径上注释函数。
//                    GCC /Clang: __attribute__((热))
//
// BOOST_COLD_PATH — 注释一个很少执行的路径 (错误处理，
//                    系统的配置，拆除。
//                    GCC /Clang: __attribute__((冷)).
// ============================================================================

#if defined(__GNUC__) || defined(__clang__)
#define BOOST_HOT_PATH __attribute__((hot))
#define BOOST_COLD_PATH __attribute__((cold))
#else
#define BOOST_HOT_PATH
#define BOOST_COLD_PATH
#endif

namespace v2::perf {

// ============================================================================
// PerfCounter 是线程局部的微秒级性能计数器。
//
// 用法示例
//   static thread_local PerfCounter counter("aoi_broadcast");
//   auto start = counter.record();
//   // ……执行热路径代码……
//   auto elapsed_us = counter.latency_us(start);
//   counter.sample(elapsed_us);
//   auto snap = counter.snapshot();  // {count, min, max, avg, p50, p99}
// ============================================================================

struct PerfSnapshot {
    std::uint64_t count = 0;
    double min_us = 0.0;
    double max_us = 0.0;
    double avg_us = 0.0;
    double p50_us = 0.0;
    double p99_us = 0.0;
};

class PerfCounter {
  public:
    explicit PerfCounter(const char* name) noexcept;

    PerfCounter(const PerfCounter&) = delete;
    PerfCounter& operator=(const PerfCounter&) = delete;

    // 记录一个时间标签 (墙上的时钟).
    // 返回可转移到 latency_us () 的不透明时刻标志。
    [[nodiscard]] std::uint64_t record() noexcept;

    // 计算自 `start` (从记录中) 以后的微秒。
    [[nodiscard]] double latency_us(std::uint64_t start) const noexcept;

    // 记录一个样本值 (微秒).
    void sample(double elapsed_us) noexcept;

    // 返回迄今为止的所有样品的统计快照。
    [[nodiscard]] PerfSnapshot snapshot() const noexcept;

    // 重新设置所有积累的样本。
    void reset() noexcept;

    // 配件。
    [[nodiscard]] const char* name() const noexcept {
        return name_;
    }

  private:
    static constexpr std::size_t kMaxSamples = 4096;

    const char* name_;

    // TLS存储 — 放置在缓存行对齐的结构中以避免伪共享。
    struct alignas(v2::memory::kCacheLineSize) CounterStorage {
        std::vector<double> samples;
        std::uint64_t sample_count = 0;
        double running_min = std::numeric_limits<double>::max();
        double running_max = std::numeric_limits<double>::min();
        double running_sum = 0.0;
    };

    CounterStorage storage_;
};

// ============================================================================
// PerfCounters定期报告的全球登记。
// ============================================================================

void register_perf_counter(PerfCounter* counter) noexcept;
void unregister_perf_counter(PerfCounter* counter) noexcept;

// 一次将所有注册的反击快照放到 spdlog 上。
// 返回丢弃的计数器数量。
std::size_t dump_all_counters() noexcept;

// 定期从定时器调用 (建议每60 秒).
void periodic_perf_report() noexcept;

} // namespace v2::perf
