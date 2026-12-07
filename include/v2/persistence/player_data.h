// 玩家数据通过 SQLite 持久化，进程内 LRU 缓存减少相同玩家的重复查询。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace v2::persistence {

/// 使用 SQLite 持久化玩家数据，并使用内存 LRU
/// 缓存，容量为 1024 项。
///
/// 所有公开方法均为线程安全。
///
/// 表结构
///   CREATE TABLE IF NOT EXISTS player_data (
///       player_id   TEXT PRIMARY KEY,
///       data        TEXT NOT NULL,
///       updated_at  INTEGER NOT NULL
///   );
class PlayerDataStorage {
  public:
    PlayerDataStorage();
    ~PlayerDataStorage();

    /// 保持 (插入或更换) 玩家数据. 在成功时返回 true.
    bool save_player(const std::string& player_id, const nlohmann::json& data);

    /// 如果玩家不存在，返回std::nullopt.
    std::optional<nlohmann::json> load_player(const std::string& player_id);

    /// 删除玩家记录. 如果已删除，则返回 true.
    bool delete_player(const std::string& player_id);

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::persistence
