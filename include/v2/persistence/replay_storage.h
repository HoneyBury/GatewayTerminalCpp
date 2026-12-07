// 回放写入交给异步引擎，回放查询仍直接读取已落盘的文件。
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "v2/persistence/write_behind_engine.h"

namespace v2::persistence {

/// 交代写到 WriteBehindEngine 并执行同步文
/// 件阅读的异步回放数据存储。
///
/// 文件布局 (默认):运行时/数据/播放/< instance_id >.json
class ReplayStorage {
  public:
    /// @param storage_dir  复制文件的根目录。
    ///                     如果它不存在，
    explicit ReplayStorage(std::filesystem::path storage_dir = "runtime/data/replays");

    ~ReplayStorage();

    // -- 写一下 ---------------------------------------------------------------

    /// 如果写回引擎压力下，
    /// 返回 false.
    bool store_replay(const std::string& instance_id, const nlohmann::json& frames_json);

    // -- 阅读 ----------------------------------------------------------------

    /// 在磁盘上同步读取以前持续的回放。
    /// 如果文件不存在或腐败，则返回 std::nullopt.
    std::optional<nlohmann::json> get_replay(const std::string& instance_id) const;

    // -- 生命周期 -----------------------------------------------------------

    void flush();
    std::uint64_t drain(std::chrono::milliseconds timeout);

    // -- 内部观察 -------------------------------------------------------

    WriteBehindMetrics metrics() const;

  private:
    std::filesystem::path storage_dir_;
    std::unique_ptr<WriteBehindEngine> engine_;

    std::filesystem::path replay_path(const std::string& instance_id) const;
};

} // namespace v2::persistence
