// 连接池协调并发访问 SQLite，连接参数控制 WAL、诊断和慢查询记录。
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>

#ifdef HAS_SQLITE
#include <sqlite3.h>

namespace v2::persistence {

/// 无线连接池 SQLite 有健康检查，
/// 缓慢查询检测和可配置的WAL模式。
///
/// 连接通过RAII手柄类进行检查，
/// 并在破坏时自动返回。
class StorageEngineSQLite {
  public:
    struct Options {
        std::string db_path = "runtime/data/gateway.db";
        int min_connections = 2;
        int max_connections = 8;
        bool wal_mode = true;
        std::chrono::milliseconds slow_query_threshold{500};
    };

    /// RAII 处理器将 Sqlite3
    /// 连接到水池的破坏。
    class Handle {
      public:
        Handle() = default;
        ~Handle();

        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;

        Handle(Handle&& other) noexcept;
        Handle& operator=(Handle&& other) noexcept;

        explicit operator bool() const noexcept {
            return db_ != nullptr;
        }
        sqlite3* get() const noexcept {
            return db_;
        }

      private:
        friend class StorageEngineSQLite;
        Handle(sqlite3* db, StorageEngineSQLite* pool);
        sqlite3* db_ = nullptr;
        StorageEngineSQLite* pool_ = nullptr;
    };

    StorageEngineSQLite();
    explicit StorageEngineSQLite(Options opts);
    ~StorageEngineSQLite();

    /// 在游泳池中获取连接 (直到一个可用).
    Handle acquire();

    /// 通过执行 SELECT 1 来检查所有合并连接是否健康。
    bool health_check();

    /// 使用已获得的连接执行查询。
    /// @param sql        SQL文本
    /// @param bind_fn    选择性结合剂 (接收sqlite3_stmt *)
    /// @param row_fn     可选的行处理函数，返回 false 停止迭代。
    bool execute(const std::string& sql, std::function<void(sqlite3_stmt*)> bind_fn = nullptr,
                 std::function<bool(sqlite3_stmt*)> row_fn = nullptr);

  private:
    void release(sqlite3* db);
    sqlite3* create_connection();
    bool configure_wal(sqlite3* db);

    Options opts_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<sqlite3*> idle_;
    std::size_t active_count_ = 0;
    std::size_t total_connections_ = 0;
    bool stopped_ = false;
};

} // namespace v2::persistence

#endif // 相关配置（HAS_SQLITE）
