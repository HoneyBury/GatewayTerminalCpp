// 匹配服务负责队列和评分配对，Raft 模式下由主节点产生匹配结果。
#pragma once
// 2.3.0 G1 : MMR -基于交友服务
// v3.0.0 B4 : Raft 领导人选举的共识

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "v3/cluster/tls_config.h"

namespace v3::cluster {
struct RaftConfig;
}

namespace v2::match {

enum class MatchMode : std::uint8_t {
    k1v1 = 0,
    k2v2 = 1,
    k4v4 = 2,
};

inline constexpr int players_for_mode(MatchMode mode) {
    switch (mode) {
    case MatchMode::k1v1:
        return 2;
    case MatchMode::k2v2:
        return 4;
    case MatchMode::k4v4:
        return 8;
    }
    return 2;
}

inline constexpr const char* to_string(MatchMode mode) {
    switch (mode) {
    case MatchMode::k1v1:
        return "1v1";
    case MatchMode::k2v2:
        return "2v2";
    case MatchMode::k4v4:
        return "4v4";
    }
    return "unknown";
}

struct MatchPlayer {
    std::string user_id;
    std::int64_t mmr = 1000;
    std::uint64_t queued_at_ms = 0;
    MatchMode mode = MatchMode::k1v1;
};

struct MatchResult {
    std::string match_id;
    MatchMode mode = MatchMode::k1v1;
    std::vector<std::string> player_ids;
    std::int64_t avg_mmr = 0;
};

struct MatchmakingConfig {
    MatchMode mode = MatchMode::k1v1;
    std::int64_t mmr_range_initial = 100;         // 最初的 MMR搜索范围
    std::int64_t mmr_range_expand_per_sec = 50;   // 每秒扩大范围
    std::uint64_t max_wait_ms = 30'000;           // 最长排队时间 (30s)
    std::uint64_t match_check_interval_ms = 1000; // 检查每一个1
};

class MatchmakingService {
  public:
    explicit MatchmakingService(std::uint16_t port);
    ~MatchmakingService();

    /// 在成功找到和执行匹配时调用回报。
    /// 返回调用收到全部 MatchResult (match_id),玩家，模式，mmr.
    /// 这从 冻结线程中调用 - 实现MUST
    /// NOT区块和SHOULD发送工作到自己的线程/ io_contexts.
    using MatchFoundCallback = std::function<void(const MatchResult& result)>;
    void set_match_found_callback(MatchFoundCallback cb);

    void start();
    void stop();
    [[nodiscard]] std::uint16_t local_port() const;

    void set_matchmaking_config(MatchmakingConfig config);

    // Raft共识配置
    void set_raft_config(v3::cluster::RaftConfig config);
    [[nodiscard]] bool is_raft_leader() const;
    void set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config);

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::match
