// 读侧通过发布的 Actor 引用快照执行广播，更新侧负责替换快照和回收。
#pragma once

#include "v2/actor/actor_message.h"
#include "v2/actor/actor_ref.h"
#include "v2/perf/hot_path_instrumentation.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <vector>

namespace v2::aoi {

// ============================================================================
// RCU -为无锁广播的受保护Actor参考列表 AOI.
//
// 热路 (广播) 将观察者列表的原子快照拍摄，
// 并没有锁定重复.编写线程 (添加/删除)
// 使用shared_mutex来序列化，复制当前列表，突变拷贝，
// 然后通过 C++20 shared_ptr原子自由函数自动发布新列表。
//
// 写结合 (倒退):
//   如果在100ms 窗口内发生超过10 个修改，
//   "batch mode" — 随后的修改仍然创造了新的快照，
//   调用方预计会进行批次更新. 100 ms 的时间过去了后，
//   并且更少于10 个修改时重置批次模式。
// ============================================================================

using ActorRefList = std::shared_ptr<const std::vector<v2::actor::ActorRef>>;

class AoiGrid {
  public:
    AoiGrid() = default;

    // 不可复制/移动。
    AoiGrid(const AoiGrid&) = delete;
    AoiGrid& operator=(const AoiGrid&) = delete;

    // ── 热路 ─────────────────────────────────────────────────────────

    // 在当前快照中向每个观察者发出信息。
    // NOT是否阻止编写者 (add_watch / remove_watch).
    BOOST_HOT_PATH void broadcast(const v2::actor::Message& message) const;

    // ── 作者的路径 ──────────────────────────────────────────────────────

    // 添加一个观察者到监视名单。 RCU 一个快照。
    void add_watch(v2::actor::ActorRef observer);

    // 从观察名单中删除一个观察者. 发布新的 RCU快照。
    void remove_watch(const v2::actor::ActorRef& observer);

    // ── 问题 ──────────────────────────────────────────────────────────

    // 获取当前快照的副本进行手动 迭代。
    [[nodiscard]] ActorRefList snapshot() const;

    // 目前的观察员数量。
    [[nodiscard]] std::size_t size() const noexcept;

    // ── 配置 ────────────────────────────────────────────────────

    void set_batch_window_ms(std::uint32_t ms) noexcept {
        batch_window_ms_ = ms;
    }
    void set_batch_threshold(std::uint32_t count) noexcept {
        batch_threshold_ = count;
    }

  private:
    // 保护编写路径 (shared_mutex 所以没有争议。
    // 读者 — 读者从来没有获得这个锁).
    mutable std::shared_mutex write_mutex_;

    // RCU保护的观察员名单。
    ActorRefList observers_{std::make_shared<const std::vector<v2::actor::ActorRef>>()};

    // ── 写合并状态 (由 write_mutex_保护) ───────────────

    std::chrono::steady_clock::time_point last_modify_time_;
    std::uint32_t modify_count_ = 0;
    bool batch_mode_ = false;
    std::uint32_t batch_window_ms_ = 100;
    std::uint32_t batch_threshold_ = 10;
};

} // namespace v2::aoi
