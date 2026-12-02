// 管理 HTTP 从注入的提供者取得健康状态和指标快照，业务状态的所有权仍在服务端。
#pragma once

#include <boost/asio/ip/tcp.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

namespace net {

// L2 HTTP 管理面（/health、/metrics*）；与 ingress / 二进制 admin 的分层见
// docs/v1-governance-layers.md。

struct HttpMetricsSnapshot {
    std::string prometheus_text;
    std::string json_text;
    std::string diagnostics_text;
    std::string diagnostics_json_text;
};

// v3.4.0: Custom route request/response types
struct HttpRequest {
    std::string target;
    std::string method;
};

struct HttpResponse {
    int status_code;
    std::string body;
    std::string content_type;
};

using RouteHandler = std::function<HttpResponse(const HttpRequest&)>;

class HttpManager {
  public:
    using MetricsProvider = std::function<HttpMetricsSnapshot()>;
    using HealthProvider = std::function<std::string()>;
    using ReadyProvider = std::function<std::string()>;

    HttpManager(boost::asio::any_io_executor ex, std::uint16_t port);
    ~HttpManager();

    HttpManager(const HttpManager&) = delete;
    HttpManager& operator=(const HttpManager&) = delete;

    void set_metrics_provider(MetricsProvider provider);
    void set_health_provider(HealthProvider provider);
    void set_ready_provider(ReadyProvider provider);
    void start();
    void stop();
    [[nodiscard]] std::uint16_t local_port() const;

    // v3.4.0: Custom route registration
    void register_route(const std::string& path, RouteHandler handler);

  private:
    void do_accept();

    boost::asio::ip::tcp::acceptor acceptor_;
    MetricsProvider metrics_provider_;
    HealthProvider health_provider_;
    ReadyProvider ready_provider_;

    // v3.4.0: Custom HTTP routes
    std::unordered_map<std::string, RouteHandler> custom_routes_;
};

} // namespace net
