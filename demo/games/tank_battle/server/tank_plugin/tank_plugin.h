// 插件把 TankWorld 接到实例接口，宿主负责实例创建、Tick 和清理。
#pragma once

#include "../tank_simulation/tank_world.h"
#include "v2/realtime/instance_plugin.h"

#include <memory>
#include <unordered_map>

namespace tank {

// ─── TankPlugin ─────────────────────────────────────────────────────
//
// Adapts the deterministic TankWorld simulation to the realtime
// instance runtime SPI.

class TankPlugin : public v2::realtime::InstancePlugin {
  public:
    TankPlugin();
    ~TankPlugin() override;

    // InstancePlugin interface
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
                                          bool is_resume) noexcept override;
    std::string build_settlement(v2::realtime::InstanceContext& ctx,
                                 const v2::realtime::SettlementContext& sctx) noexcept override;
    v2::realtime::Snapshot
    build_resume_snapshot(v2::realtime::InstanceContext& ctx,
                          const v2::realtime::PlayerContext& player) noexcept override;

  private:
    TankWorld world_;
    std::unordered_map<std::string, std::uint64_t> last_seqs_;
    bool initialised_ = false;
};

} // namespace tank
