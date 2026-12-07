// 传输抽象允许替换连接实现，连接池通过工厂获取对应实例。
#pragma once
// SDK v4.2.1:运输抽象层。
// 允许插电式运输 (TCP, WebSocket,模拟用于测试).

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace boost_gateway {
namespace sdk {
namespace transport {

using ReceiveCallback = std::function<void(const std::vector<char>& data)>;

class ITransport {
  public:
    virtual ~ITransport() = default;

    virtual bool connect(const std::string& host, std::uint16_t port,
                         std::chrono::milliseconds timeout) = 0;
    virtual void disconnect() = 0;
    virtual bool is_connected() const = 0;
    virtual bool send(const std::vector<char>& data) = 0;

    /// 封锁收到时隔，返回时隔空向量。
    virtual std::vector<char> receive(std::chrono::milliseconds timeout) = 0;

    /// 同步接收回电话 (从运输线程调用).
    virtual void set_receive_callback(ReceiveCallback cb) = 0;

    // ── 异步操作 ──────────────────────────────────────────────────

    /// 同步连接与回调
    virtual void async_connect(const std::string& host, std::uint16_t port,
                               std::function<void(bool)> callback) = 0;

    /// 随着回调 (bytes_sent或错误) 的异步发送
    virtual void async_send(const std::string& data, std::function<void(bool)> callback) = 0;

    /// 设置 async 接收回调 (当数据到来时调用)
    virtual void set_async_receive_callback(std::function<void(const std::string&)> callback) = 0;
};

// ── 连接池 ──────────────────────────────────────────────────

struct PoolConfig {
    std::size_t max_connections = 4;
    std::chrono::milliseconds connect_timeout{5000};
    std::chrono::milliseconds health_check_interval{10000};
    std::uint32_t max_retries = 3;
};

class ConnectionPool {
  public:
    using TransportFactory = std::function<std::unique_ptr<ITransport>()>;

    explicit ConnectionPool(PoolConfig config, TransportFactory factory);
    ~ConnectionPool();

    ConnectionPool(const ConnectionPool&) = delete;
    ConnectionPool& operator=(const ConnectionPool&) = delete;

    /// 获取连接的传输连接 (可能会阻塞 到一个可用).
    ITransport* acquire();

    /// 释放一个运输回游泳池。
    void release(ITransport* transport);

    /// 连接所有集成运输到主机：端口。
    bool connect_all(const std::string& host, std::uint16_t port);

    /// 切断所有东西。
    void disconnect_all();

    [[nodiscard]] std::size_t available() const;
    [[nodiscard]] std::size_t total() const;

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

// ── 工厂功能 ─────────────────────────────────────────────────

/// 创建一个由 Boost.Asio支持的TCP运输。
std::unique_ptr<ITransport> make_tcp_transport();

} // namespace transport
} // namespace sdk
} // namespace boost_gateway
