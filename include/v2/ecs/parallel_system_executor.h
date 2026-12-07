// 执行器按系统依赖分阶段调度，阶段完成后才开始依赖该阶段的后续任务。
#pragma once

#include "v2/ecs/frame_context.h"
#include "v2/ecs/system.h"
#include "v2/perf/hot_path_instrumentation.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace v2::ecs {

class World;

// ============================================================================
// SystemExecutor (基础)
//
// 提供了共同的界面.基础实现将所
// 有系统连续运行 (与SimpleWorld::tick一样).
// ParallelSystemExecutor被覆盖以同时运行独立系统。
// ============================================================================

class SystemExecutor {
  public:
    virtual ~SystemExecutor() = default;

    // 执行所有已注册的系统，用于给定的世界和框架背景。
    // 返回执行的系统数量。
    virtual std::size_t execute_all(World& world, const FrameContext& ctx) = 0;

    // 添加一个系统及其元数据 (依赖性).
    virtual void add_system(std::unique_ptr<System> system, SystemMetadata metadata = {}) = 0;

    // 删除所有系统。
    virtual void clear() noexcept = 0;

    // 已注册系统数量
    [[nodiscard]] virtual std::size_t size() const noexcept = 0;
};

// ============================================================================
// SequentialSystemExecutor
//
// 默认实现：在调用线程上按注册
// 顺序运行所有系统.相当于 SimpleWorld::tick().
// ============================================================================

class SequentialSystemExecutor final : public SystemExecutor {
  public:
    BOOST_HOT_PATH
    std::size_t execute_all(World& world, const FrameContext& ctx) override;

    void add_system(std::unique_ptr<System> system, SystemMetadata metadata = {}) override;

    void clear() noexcept override;
    [[nodiscard]] std::size_t size() const noexcept override;

  private:
    struct SystemEntry {
        std::unique_ptr<System> system;
        SystemMetadata metadata;
    };

    std::vector<SystemEntry> entries_;
};

// ============================================================================
// ParallelSystemExecutor
//
// 在整个工艺范围内的有限的员工池上执行独立系统。
//
// 算法：
//   1.按其被申报的依赖性对系统列表进行拓扑 排序。
//   2. 在一个阶段内分为 "stages" — ,每个系统都没有依赖性
//      在同一阶段的另一种系统上 (它们可以同时运行).
//   3. 按顺序执行每个阶段，在一个阶段内运行所有系统的常驻工作线程，
//      而调用方则在线执行一个系统。
//   4. 假设没有输入元数据的系统不依赖于任何东西，
//      并被放置在第一阶段。
// ============================================================================

class ParallelSystemExecutor final : public SystemExecutor {
  public:
    BOOST_HOT_PATH
    std::size_t execute_all(World& world, const FrameContext& ctx) override;

    void add_system(std::unique_ptr<System> system, SystemMetadata metadata = {}) override;

    void clear() noexcept override;
    [[nodiscard]] std::size_t size() const noexcept override;

    // 如果系统发生变化，
    // 则自动调用 execute_all (),但在批量
    // 注册后可以手动调用以抵免成本。
    void rebuild_stages();

  private:
    struct SystemEntry {
        std::unique_ptr<System> system;
        SystemMetadata metadata;
    };

    std::vector<SystemEntry> entries_;
    bool dirty_ = true;

    // 阶段列表：每个阶段是指数向量为_输入。
    std::vector<std::vector<std::size_t>> stages_;

    // 从输入_构建拓扑 阶段。
    void build_stages();
};

} // namespace v2::ecs
