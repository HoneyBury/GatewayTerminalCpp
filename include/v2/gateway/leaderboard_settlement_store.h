// 批次集合代表待补交记录，永久拒绝逐条归档，完成后才清理批次文件。
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace v2::gateway {

struct LeaderboardSettlement {
    std::string key;
    std::string user_id;
    std::string payload;
};

struct LeaderboardSettlementBatch {
    std::uint64_t sequence = 0;
    std::uint64_t enqueued_at_ms = 0;
    std::vector<LeaderboardSettlement> scores;
};

struct LeaderboardSettlementLimits {
    std::size_t batches = 4096;
    std::uint64_t bytes = 64 * 1024 * 1024;
};

class LeaderboardSettlementStore {
  public:
    explicit LeaderboardSettlementStore(std::filesystem::path directory,
                                        LeaderboardSettlementLimits limits = {});
    ~LeaderboardSettlementStore();

    [[nodiscard]] std::vector<LeaderboardSettlementBatch> load();
    std::uint64_t append(const LeaderboardSettlementBatch& batch);
    void reject(const LeaderboardSettlement& score, const std::string& reason) const;
    void complete(std::uint64_t sequence);
    [[nodiscard]] bool full() const;
    [[nodiscard]] std::uint64_t pending_bytes() const;

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::gateway
