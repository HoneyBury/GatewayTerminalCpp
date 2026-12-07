// 插件实现业务行为，实例运行时驱动挂载、输入、快照及结算回调。
#pragma once

#include "v2/realtime/realtime_instance_types.h"

#include <memory>
#include <string>
#include <vector>

namespace v2::realtime {

// ─── 业务插件接口 ──────────────────────────────────────────────────
//
// 实现此接口，将业务逻辑接入实时实例运行时。
// 运行时负责实例的生命周期和调度。
// 插件负责实现具体的业务规则。
//
// ## 异常隔离
//
// 运行时使用 try/catch 保护所有允许抛出异常的插件调用。
// 带有 noexcept 的方法按约定不得抛出异常。
// 如果未标记 noexcept 的方法抛出异常，
// 运行时会捕获异常，用 AUDIT_LOG 记录，并使用
// 安全的默认返回值继续执行。运行时会保留实例，
// 便于通过指标和诊断信息
// 观察异常。
//
// ## 线程安全
//
// 运行时从内部线程调用插件方法，
// 调用期间持有实例锁。插件不得阻塞或递归调用
// 运行时。需要转移耗时工作时，
// 插件必须使用自己的线程池。
//
// ## noexcept 约定
//
// 标记 noexcept 的方法位于每帧执行的热路径上，
// 不得抛出异常，否则将调用 std::terminate。
// 插件实现需要在这些方法内部
// 处理所有错误条件。

class InstancePlugin {
  public:
    virtual ~InstancePlugin() = default;

    // ── 生命周期回调 ───────────────────────────────────────────────────
    //
    // 这些回调在实例生命周期内至多调用一次。
    // 回调可以抛出异常，运行时会捕获并记录。

    // 创建实例时调用。
    // 调用发生在分配 InternalInstance 之后，
    // 将实例加入运行时的映射表之前。
    //
    // 前置条件：
    //   - instance_ctx 的字段均已填充，包括 instance_id、room_id、
    //     instance_type 玩家们 tick_interval_ms、 max_frames、
    //     resume_window_ms 和 created_at_ms。
    //   - instance_ctx.plugin_state 为 nullptr。
    //
    // 后置条件：
    //   - 插件应分配其仿真状态，并通过
    //     instance_ctx.plugin_state 保存。
    //
    // 错误处理：
    //   - 此方法抛出异常时，创建失败，运行时
    //     不会将此实例加入映射表。
    //     调用方收到空的 instance_id。
    //   - AUDIT_LOG 记录失败原因。
    virtual void on_instance_created(InstanceContext& instance_ctx) = 0;

    // 运行时释放实例前调用。已分配 instance_ctx.plugin_state
    // 的插件必须在此释放状态，并将指针设为 nullptr。
    // on_instance_created() 分配状态后抛出异常时，
    // 也会执行此回调。
    virtual void on_instance_destroyed(InstanceContext& instance_ctx) noexcept {
        instance_ctx.plugin_state = nullptr;
    }

    // 玩家加入已有实例时调用，
    // 例如匹配成功后加入实例，
    // 或在对局开始后加入。
    //
    // 前置条件：
    //   - instance_ctx 有效，且实例处于
    //     kWaitingPlayers 或 kRunning 状态。
    //   - instance_ctx.players 中尚无该 player.user_id。
    //
    // 后置条件：
    //   - 插件应更新内部的玩家列表或状态。
    //   - 回调返回后，运行时将玩家追加到
    //     instance_ctx.players。
    //     插件不得直接修改该列表。
    //
    // 错误处理：
    //   - 运行时捕获并记录异常。
    //     运行时仍会登记玩家加入，
    //     但插件的内部状态可能不一致。
    virtual void on_player_join(InstanceContext& instance_ctx, const PlayerContext& player) = 0;

    // 玩家离开或断开连接时调用。
    //
    // 前置条件：
    //   - instance_ctx 有效，且实例的玩家列表
    //     中存在 player.user_id。
    //
    // 后置条件：
    //   - 插件应从内部状态移除该玩家。
    //     如果所有玩家均已离开，
    //     插件可以选择结束实例。
    //
    // 错误处理：
    //   - 运行时捕获并记录异常，
    //     并继续处理玩家离开。
    virtual void on_player_leave(InstanceContext& instance_ctx, const PlayerContext& player) = 0;

    // ── 输入处理 ──────────────────────────────────────────────────────
    //
    // 在 tick_instance() 中，对每条出队输入调用。
    // 回调可以抛出异常。运行时会捕获异常，
    // 并拒绝这条输入。

    // 处理一条输入。
    // 插件应根据输入更新仿真状态。
    //
    // 前置条件：
    //   - instance_ctx 有效，且实例处于 kRunning 或
    //     kWaitingPlayers 状态。
    //   - input.instance_id 必须等于 instance_ctx.instance_id。
    //
    // 后置条件：
    //   - 返回 InputResult，通过 accepted 表明是否接收输入。
    //   - 接收的输入将加入
    //     frame_ctx.inputs_this_tick。
    //   - 拒绝的输入由运行时丢弃，随后继续处理其他输入。
    //
    // 错误处理：
    //   - 运行时捕获异常，将输入视为已拒绝，
    //     并且不将其加入 frame_ctx.inputs_this_tick。
    //   - AUDIT_LOG 记录失败原因。
    virtual InputResult on_input(InstanceContext& instance_ctx, const InputEnvelope& input) = 0;

    // ── 帧推进与仿真 ───────────────────────────────────────────────────
    //
    // 每帧调用一次。此方法位于热路径上，必须标记 noexcept。
    // 插件必须在方法内部处理所有错误。

    // 推进一帧仿真。插件应根据累计输入
    // 更新仿真状态。输入由 frame_ctx.inputs_this_tick 提供，
    // 并返回以下信息。
    //   - pushes_sent 为本帧生成的推送数量，
    //     供指标统计使用。
    //   - 实例应结束时将 should_finish 设为 true，
    //     例如满足胜利条件或所有玩家均已完成。
    //   - 仅当 should_finish 为 true 时，finish_reason 才有意义。
    //
    // 前置条件：
    //   - instance_ctx 有效，且实例处于 kRunning 状态。
    //   - frame_ctx.frame_number 大于零，
    //     且单调递增。
    //   - frame_ctx.inputs_this_tick 包含上一帧以来
    //     所有已出队的输入。
    //
    // 后置条件：
    //   - 插件内部状态已向前推进一帧。
    //   - 返回的 TickStats 准确反映本帧的执行结果。
    //
    // noexcept 约定：
    //   此方法在每帧的推进循环中调用，
    //   不得抛出异常。
    //
    // 错误处理：
    //   - 违反 noexcept 约定抛出异常时，
    //     会调用 std::terminate。插件实现必须
    //     在内部处理所有错误。
    virtual TickStats on_tick(InstanceContext& instance_ctx,
                              const FrameContext& frame_ctx) noexcept = 0;

    // ── 快照与结算 ────────────────────────────────────────────────────
    //
    // 以下方法将实例状态转换为可序列化的表示。
    // 快照在每帧生成，结算仅在结束时生成。
    // 这些方法必须标记 noexcept。

    // 构造实例的当前状态快照。
    // 快照以类型为 kSnapshotAvailable 的 InstanceEvent 发出。
    //
    // 前置条件：
    //   - instance_ctx 有效，且插件已通过
    //     on_instance_created 初始化。
    //
    // 后置条件：
    //   - 返回 Snapshot，当前游戏状态编码在
    //     payload 字节串中。
    //     运行时不解析该字节串。
    //   - 方法返回后，运行时设置 snapshot.frame_number。
    //   - is_resume 为 true 时，快照应提供足够的状态，
    //     使重连玩家能够重建游戏世界。
    //
    // noexcept 约定：
    //   此方法在热路径上每帧调用一次，
    //   不得抛出异常。
    //
    // 错误处理：
    //   - 抛出异常会调用 std::terminate。
    //     插件必须在内部处理错误。
    virtual Snapshot build_snapshot(InstanceContext& instance_ctx,
                                    bool is_resume = false) noexcept = 0;

    // 实例结束时生成结算负载。
    // 返回的字符串存入 SettlementContext.result_payload，
    // 随 kInstanceFinished 事件发出。
    //
    // 前置条件：
    //   - instance_ctx 有效，且实例处于 kFinishing 或 kFinished 状态。
    //   - settlement_ctx 包含结束原因和
    //     总帧数。
    //
    // 后置条件：
    //   - 返回表示最终结果的字符串，运行时不解析其内容。
    //     例如可以用 JSON 保存各玩家的成绩。
    //
    // noexcept 约定：
    //   此方法在实例结束时调用，标记 noexcept 以保持接口约定一致。
    //
    // 错误处理：
    //   - 抛出异常会调用 std::terminate。
    virtual std::string build_settlement(InstanceContext& instance_ctx,
                                         const SettlementContext& settlement_ctx) noexcept = 0;

    // 为重连玩家生成恢复快照。
    // 快照应包含最少的必要状态，
    // 使玩家能够重建自己看到的游戏世界。
    //
    // 前置条件：
    //   - instance_ctx 有效。
    //   - instance_ctx.players 中存在 player.user_id。
    //
    // 后置条件：
    //   - 返回 is_resume 为 true 的 Snapshot。
    //     负载应包含足以恢复玩家视图的状态。
    //
    // noexcept 约定：
    //   处理重连时调用，标记 noexcept 以保持接口约定一致。
    //
    // 错误处理：
    //   - 抛出异常会调用 std::terminate。
    virtual Snapshot build_resume_snapshot(InstanceContext& instance_ctx,
                                           const PlayerContext& player) noexcept = 0;
};

// ─── 工厂类型 ──────────────────────────────────────────────────────

using InstancePluginFactory = std::unique_ptr<InstancePlugin> (*)();

} // namespace v2::realtime
