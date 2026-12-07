// 事件序号和聚合、类型索引对齐，读取接口返回可供重放的事件记录。
#pragma once
// 3.1.0: Redis - 支持事件存储实现 IEventStore.
// 在 Redis列表中，事件被按 aggregate_id键存储为JSON字符串。
// 当Redis不可用时，操作将空/ false 优雅地返回。

#include "v3/persistence/event_store.h"
#include "v3/persistence/redis_client.h"

#include <memory>

namespace v3::persistence {

class RedisEventStore : public IEventStore {
  public:
    struct Config {
        RedisClient::Config redis;
        std::string key_prefix = "es"; // Redis关键名称空间
    };

    explicit RedisEventStore(Config config);
    ~RedisEventStore() override;

    RedisEventStore(const RedisEventStore&) = delete;
    RedisEventStore& operator=(const RedisEventStore&) = delete;

    bool append(EventRecord event) override;
    std::vector<EventRecord> read(const std::string& aggregate_id, std::uint64_t from_sequence = 0,
                                  std::uint64_t max_count = 100) override;
    [[nodiscard]] std::uint64_t latest_sequence(const std::string& aggregate_id) const override;
    std::vector<EventRecord> read_by_type(const std::string& event_type,
                                          std::uint64_t max_count = 100) override;
    [[nodiscard]] std::uint64_t total_events() const override;

    /// 直接访问底层 Redis客户端 (排行榜等).
    [[nodiscard]] RedisClient& client();
    [[nodiscard]] bool redis_available() const;
    [[nodiscard]] const std::string& key_prefix() const;

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v3::persistence
