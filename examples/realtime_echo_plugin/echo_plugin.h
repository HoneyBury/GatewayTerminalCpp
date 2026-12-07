// 最小插件将最近的输入写入快照，用于展示实例回调顺序。
// EchoRealtimePlugin — 一个最小的 InstancePlugin演示
//
// 这种插件在下一个快照中回复了每次
// 接收的输入负载.它显示InstancePlugin SPI合同：
//   - on_instance_created:初始化状态
//   - on_input:存储最新的输入负载
//   - on_tick:进步内部帧计数器 (无模拟)
//   - build_snapshot:作为快照返回存储的输入负载
//   - build_settlement：以 JSON 返回总帧数。
//
// SPDX-License-Identifier: MIT

#pragma once

#include "v2/realtime/instance_plugin.h"

#include <string>

namespace echo_plugin {

// ─── EchoPlugin ─────────────────────────────────────────────────────
//
// 存储每个用户的最新输入负载，
// 并在下一个快照中回复。

class EchoPlugin : public v2::realtime::InstancePlugin {
  public:
    void on_instance_created(v2::realtime::InstanceContext& ctx) override;
    void on_player_join(v2::realtime::InstanceContext& ctx,
                        const v2::realtime::PlayerContext& player) override;
    void on_player_leave(v2::realtime::InstanceContext& ctx,
                         const v2::realtime::PlayerContext& player) override;
    v2::realtime::InputResult on_input(v2::realtime::InstanceContext& ctx,
                                       const v2::realtime::InputEnvelope& input) override;
    v2::realtime::TickStats on_tick(v2::realtime::InstanceContext& ctx,
                                    const v2::realtime::FrameContext& frame_ctx) noexcept override;
    v2::realtime::Snapshot build_snapshot(v2::realtime::InstanceContext& ctx,
                                          bool is_resume = false) noexcept override;
    std::string
    build_settlement(v2::realtime::InstanceContext& ctx,
                     const v2::realtime::SettlementContext& settlement_ctx) noexcept override;
    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext& ctx,
                          const v2::realtime::PlayerContext& player) noexcept override;

  private:
    int tick_count_ = 0;
    std::string latest_input_payload_;
};

// 在 InstanceRuntime 中注册的工厂功能
std::unique_ptr<v2::realtime::InstancePlugin> create_echo_plugin();

} // namespace echo_plugin
