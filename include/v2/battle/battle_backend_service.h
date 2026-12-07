// 独立 Battle 进程负责实例、回放和归档，资源统计用于验证局终回收。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "v2/data/cached_battle_data_store.h"
#include "v3/cluster/tls_config.h"

namespace v2::battle {

struct BattleBackendResourceStats {
    std::size_t runtime_instances = 0;
    std::size_t frame_states = 0;
    std::size_t last_tick_states = 0;
    std::size_t snapshot_states = 0;
    std::size_t active_replays = 0;
    std::size_t completed_replays = 0;
    std::size_t item_states = 0;
    std::size_t pending_snapshots = 0;
    std::size_t pending_settlements = 0;
};

class BattleBackendService {
  public:
    explicit BattleBackendService(std::uint16_t port);
    ~BattleBackendService();

    void start();
    void stop();
    [[nodiscard]] std::uint16_t local_port() const;

    /// 快照活动和限制后退状态，用于生命周期验证。
    [[nodiscard]] BattleBackendResourceStats resource_stats() const;
    void set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config);

    /// 选择用于所有战斗实例的实例插件类型。
    /// 支持值："battle" (默认，使用BattleInstancePlugin).
    /// 在 "tank_battle" 中，启用BOOST_BUILD_TANK_DEMO并查看演示/游戏/ tank_battle /.
    void set_instance_type(const std::string& type);

    /// 设置存档库，以保存战斗快照和结果。
    void set_archive_store(std::unique_ptr<v2::data::CachedBattleDataStore> store);

    /// 方便性：在给定的路径上创建一个
    /// JsonFileBattleDataStore包裹在一个 CachedBattleDataStore,并设置为档案存储器。
    void set_archive_path(const std::string& path);

    /// 设置异步回放存储目录. 在
    /// <路径>/回放时创建ReplayStorage.在战斗结束时，
    /// 回放框架自动保存。
    void set_replay_storage_dir(const std::string& path);

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::battle
