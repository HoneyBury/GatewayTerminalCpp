// BackendConnection 串行使用同一个套接字，取消令牌可使补交提前离开等待。
#pragma once

#include "v2/service/backend_envelope.h"
#include "v3/cluster/tls_config.h"

#include <stop_token>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace v2::service {

struct BackendConnectionRetryOptions {
    std::uint32_t max_retries = 3;
    std::chrono::milliseconds initial_backoff{100};
    std::chrono::milliseconds max_backoff{2000};
    double jitter_factor = 0.1;
};

struct BackendConnectionOptions {
    std::string host = "127.0.0.1";
    std::uint16_t port = 0;
    std::chrono::milliseconds timeout = std::chrono::milliseconds(5000);
    std::chrono::milliseconds connect_timeout = std::chrono::milliseconds(1000);

    // 暂时故障的指数反弹试验。
    // 在 max_retries > 0 时，
    // send_request将在放弃之前再尝试写/阅读失误的指数值回复。
    BackendConnectionRetryOptions retry_options{};

    // v3.3.2:飞行中最大的同时请求 (隔离套接字).
    // 0 =无限 (默认). 当设置时，send_request 等待一个半径。
    std::uint32_t max_concurrent_requests = 0;

    // TLS默认启动. 设置BOOST_DISABLE_TLS =1 去禁用。
    bool tls_enabled = true;

    // 对于加密服务间通信，可选的TLS配置。
    // 当设置时，BackendConnection在 TCP连接后执行TLS握手。
    std::optional<v3::cluster::TlsSessionConfig> tls_config{};
};

class BackendConnection {
  public:
    enum class Availability {
        kConnected,
        kBusy,
        kDisconnected,
    };

    enum class FailureStage {
        kNone,
        kNotConnected,
        kWrite,
        kRead,
    };

    explicit BackendConnection(BackendConnectionOptions options);
    ~BackendConnection();

    BackendConnection(const BackendConnection&) = delete;
    BackendConnection& operator=(const BackendConnection&) = delete;
    BackendConnection(BackendConnection&&) = delete;
    BackendConnection& operator=(BackendConnection&&) = delete;

    bool connect();

    [[nodiscard]] std::optional<BackendEnvelope> send_request(BackendEnvelope request,
                                                              std::stop_token stop = {});

    /// 在暂时故障的情况下，发送一个自动重新尝试的请求。
    /// 复数使用指数式反转与焦躁。
    [[nodiscard]] std::optional<BackendEnvelope> send_request_with_retry(BackendEnvelope request);

    /// 试图获得隔舱 许可证.
    /// 如果超过 max_concurrent_requests (不封锁),则返回false.
    [[nodiscard]] bool try_acquire_permit();

    /// 发放以前获得的隔舱 许可证。
    void release_permit();

    void close();

    [[nodiscard]] bool is_connected() const;
    // 在飞行中同步的 RPC 后面，池组选择不得被阻塞。
    [[nodiscard]] Availability availability() const;
    [[nodiscard]] FailureStage last_failure_stage() const noexcept {
        return last_failure_stage_;
    }
    [[nodiscard]] std::uint32_t active_requests() const noexcept {
        return active_requests_;
    }

    /// 返回 true 如果连接是用TLS固定的。
    [[nodiscard]] bool is_tls_enabled() const {
        return options_.tls_config.has_value();
    }

  private:
    bool tls_handshake();
    void close_transport(bool graceful);

    std::optional<BackendEnvelope> do_send(BackendEnvelope request, std::stop_token stop = {});

    std::optional<BackendEnvelope> attempt_send_with_retry(BackendEnvelope request,
                                                           std::uint32_t remaining_retries,
                                                           std::chrono::milliseconds backoff);

    BackendConnectionOptions options_;
    boost::asio::io_context io_context_;
    std::unique_ptr<boost::asio::ip::tcp::socket> socket_;
    std::unique_ptr<boost::asio::ssl::context> ssl_context_;
    std::unique_ptr<boost::asio::ssl::stream<boost::asio::ip::tcp::socket&>> ssl_stream_;
    FailureStage last_failure_stage_ = FailureStage::kNone;
    mutable std::recursive_mutex mutex_;
    std::atomic<std::uint32_t> active_requests_{0};
};

} // namespace v2::service
