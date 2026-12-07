// 运行时拥有实例状态，宿主通过事件接收快照和结算并决定如何发送或持久化。
#pragma once

#include "v2/perf/hot_path_instrumentation.h"
#include "v2/realtime/instance_plugin.h"
#include "v2/realtime/realtime_instance_types.h"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace v2::realtime {

// ─── 从运行时间返回电话给所有者 ────────────────────────────────
//
// 运行时所有者 (e.g.一个后端服务) 接收这些事件，
// 并负责将快照推到连接的会议。

struct InstanceEvent {
    enum class Type {
        kInstanceCreated,
        kInstanceFinished,
        kPlayerJoined,
        kPlayerLeft,
        kSnapshotAvailable,
        kInputRejected,
        kError,
    };

    Type type = Type::kError;
    std::string instance_id;
    std::string user_id;

    // 对于 kSnapshotAvailable
    Snapshot snapshot{};

    // 对于 kInstanceFinished
    SettlementContext settlement{};
};

using InstanceEventCallback = std::function<void(const InstanceEvent&)>;

// ─── 标记定时器回调 ────────────────────────────────────────────

using TickTimerCallback = std::function<void(const std::string& instance_id)>;

// ─── 运行时间配置 ─────────────────────────────────────────

struct RuntimeConfig {
    std::uint32_t max_instances = 1024;
    std::uint32_t global_input_queue_limit = 4096;
    bool enable_tick_timer = true;
};

// ─── 实时实例运行时间 ──────────────────────────────────────
//
// 管理所有实时实例的生命周期，
// 点击计划，输入队列和快照生成.通过
// InstancePlugin注射商业逻辑。

class InstanceRuntime {
  public:
    explicit InstanceRuntime(RuntimeConfig config = {});
    ~InstanceRuntime();

    // 不可复制或移动
    InstanceRuntime(const InstanceRuntime&) = delete;
    InstanceRuntime& operator=(const InstanceRuntime&) = delete;

    // 登记一个插件工厂为例类型。
    // 每次调用create_instance () 时都会调用给工厂。
    void register_plugin(const std::string& instance_type, InstancePluginFactory factory);

    // 首次创建实例前设置回调。
    // 此后，回调配置在运行时的整个生命周期内固定。
    [[nodiscard]] bool set_event_callback(InstanceEventCallback callback);

    // ─── 实例生命周期 ──────────────────────────────────────

    // 创建一个新的实例. 在成功时返回instance_id,在失败时空。
    // 插件的 on_instance_created () 被同步调用。
    std::string create_instance(const std::string& instance_id, const std::string& room_id,
                                const std::string& instance_type,
                                const std::vector<PlayerContext>& players,
                                std::uint32_t tick_interval_ms = 33, std::uint32_t max_frames = 0,
                                std::uint32_t resume_window_ms = 30000);

    // 摧毁一个实例，清理资源。
    void destroy_instance(const std::string& instance_id);

    // 连接或分离一个玩家，而不暴露可变实例状态。
    // 插件 帧是同步运行的;在释放实例锁后发出事件，
    // 因此回调可以安全查询运行时间。
    PlayerLifecycleResult attach_player(const std::string& instance_id,
                                        const PlayerContext& player);
    PlayerLifecycleResult detach_player(const std::string& instance_id, const std::string& user_id);

    // 提交输入到一个实例.返回输入结果
    InputResult submit_input(const InputEnvelope& input);

    // 在实例锁下同步应用输入. 当权威的接受/拒绝
    // 结果是RPC的一部分时，服务处理人员使用此方法。
    InputResult process_input_immediate(const InputEnvelope& input);

    // 要求实例完成。
    void finish_instance(const std::string& instance_id,
                         FinishReason reason = FinishReason::kUserRequested);

    // 给一个重新连接的玩家拍摄简历。
    // 如果没有找到实例或玩家，返回空洞的快照。
    [[nodiscard]] Snapshot get_resume_snapshot(const std::string& instance_id,
                                               const std::string& user_id);

    // ─── 标签 / 前提 ──────────────────────────────────────────

    // 单个实例，通过滤 点定时器或手动调用
    BOOST_HOT_PATH TickStats tick_instance(const std::string& instance_id,
                                           std::uint32_t frame_number, std::int64_t tick_start_ms);

    // 标记所有运行实例，返回每个情况的统计数据。
    std::vector<TickStats> tick_all(std::int64_t tick_start_ms);

    // ─── 查询 ──────────────────────────────────────────────────

    [[nodiscard]] bool contains_instance(const std::string& instance_id) const;
    [[nodiscard]] InstanceState get_instance_state(const std::string& instance_id) const;
    [[nodiscard]] std::vector<InstanceSnapshot> list_instances() const;
    [[nodiscard]] std::size_t instance_count() const;
    [[nodiscard]] std::size_t instance_capacity() const;

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::realtime
